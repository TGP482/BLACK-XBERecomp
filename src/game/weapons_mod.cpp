// Mod weapons: each folder of mods/weapons beside the executable is a weapon of its own, carried besides the game's.
// F7 draws the next one, F6 the one before, F5 puts it away (keys in mods/weapons/settings.txt). Deleting a folder
// removes that weapon, an empty or missing mods/weapons leaves the game as it was.
//
// The game has no room for weapons of its own making: a mod weapon's shots go out through the game weapon in hand,
// its carrier. While it is drawn the carrier's model is hidden and the mod's drawn, the carrier's ammo is put away
// and the mod weapon's own magazine and reserve put in its place, and its hits and rate of fire are scaled by the
// mod's. Putting it away, or changing the game weapon, gives the carrier its ammo back.
//
// What the game tells: the player's weapon (+0x29C), its state (+0xD8), its ammo (+0xF4), its zoom, and each shot
// (the wait between shots, hooks.cpp). Which states are a reload or a weapon change is read from settings.txt, and
// every state change can be logged ("weapons: state") so they can be checked against the game.
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "app/app.h"
#include "common/options.h"
#include "common/weapon_pack.h"
#include "core/log.h"
#include "d3d/weapon_draw.h"
#include "game/layout.h"
#include "sound/sound.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

namespace weapons_mod {

namespace {

namespace fs = std::filesystem;

// world, player and weapon fields (hooks.cpp names the same)
constexpr uint32_t kWorldLevelState = 0x5AE0;  // 0x1C in play
constexpr uint32_t kWorldMode = 0xF4;          // 2 in play
constexpr uint32_t kPlayerWeapon = 0x29C;
constexpr uint32_t kPlayerZoom = 0x2A4;
constexpr uint32_t kWeaponOwner = 0xF0;
constexpr uint32_t kWeaponState = 0xD8;
constexpr uint32_t kWeaponAmmo = 0xF4;
// ammo: the rounds in all, the magazine's among them; a shot takes one from each (0x1EFBBB)
constexpr uint32_t kAmmoTotal = 0x14;
constexpr uint32_t kAmmoClip = 0x18;

struct Settings {
    std::set<uint32_t> reload_states{4, 5};
    std::set<uint32_t> change_states{8};
    float fov = 90;          // horizontal degrees on a 4:3 frame at the game's viewmodel setting
    bool mirror = true;      // models made for the left hand are drawn mirrored
    bool fire_sound = true;  // the mod's shot over the game's own
    float volume = 1;
    float aim_hide_zoom = 1.5f;  // a weapon hidden while aiming goes at this zoom
    bool log_states = false;
    int next_key = VK_F7;
    int prev_key = VK_F6;
    int holster_key = VK_F5;
};

Settings g_set;
bool g_loaded = false;

fs::path Dir() { return app::ExeDir() / "mods" / "weapons"; }

std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(uint8_t(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(uint8_t(s[i]))) i++;
    return s.substr(i);
}

std::set<uint32_t> Numbers(const std::string& v) {
    std::set<uint32_t> out;
    std::stringstream ss(v);
    for (std::string t; std::getline(ss, t, ',');)
        if (!Trim(t).empty()) out.insert(uint32_t(std::strtoul(Trim(t).c_str(), nullptr, 0)));
    return out;
}

// F1 to F12, a letter or a digit; 0 for none
int KeyCode(std::string name) {
    for (char& c : name) c = char(std::toupper(uint8_t(c)));
    if (name.size() == 1 && (std::isalnum(uint8_t(name[0])))) return name[0];
    if (name.size() >= 2 && name[0] == 'F') {
        int n = std::atoi(name.c_str() + 1);
        if (n >= 1 && n <= 12) return VK_F1 + n - 1;
    }
    if (name == "NONE") return 0;
    LOGE("weapons: settings.txt: no key %s", name.c_str());
    return -1;
}

void SetKey(int& key, const std::string& value) {
    int code = KeyCode(value);
    if (code >= 0) key = code;
}

void Load() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream f(Dir() / "settings.txt");
    for (std::string line; std::getline(f, line);) {
        line = Trim(line);
        size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
        if (k == "reload_states") g_set.reload_states = Numbers(v);
        else if (k == "change_states") g_set.change_states = Numbers(v);
        else if (k == "fov") g_set.fov = std::strtof(v.c_str(), nullptr);
        else if (k == "mirror") g_set.mirror = v == "1";
        else if (k == "fire_sound") g_set.fire_sound = v == "1";
        else if (k == "volume") g_set.volume = std::strtof(v.c_str(), nullptr);
        else if (k == "aim_hide_zoom") g_set.aim_hide_zoom = std::strtof(v.c_str(), nullptr);
        else if (k == "log_states") g_set.log_states = v == "1";
        else if (k == "next_key") SetKey(g_set.next_key, v);
        else if (k == "prev_key") SetKey(g_set.prev_key, v);
        else if (k == "holster_key") SetKey(g_set.holster_key, v);
    }
    weapons::All();
}

uint32_t Player() { return R32(kWorld) ? R32(kWorld) + kWorldPlayer : 0; }

bool InPlay() {
    uint32_t world = R32(kWorld);
    return world && R32(world + kWorldLevelState) == 0x1C && R32(world + kWorldMode) == 2;
}

// ---- sounds: a few voices of the game's mixer, round robin ----------------------------------------------------
void Play(const weapons::Sound* s, float volume) {
    if (!s || s->pcm.empty()) return;
    static std::map<const weapons::Sound*, uint32_t> data;  // its samples in guest memory
    static uint32_t voice[8] = {};
    static uint32_t next = 0;
    std::lock_guard<std::recursive_mutex> lock(sound::g_lock);
    sound::Start();
    uint32_t bytes = uint32_t(s->pcm.size() * 2);
    uint32_t& at = data[s];
    if (!at) {
        at = mem::AllocContiguous(bytes, 0, 0xFFFFFFFF, 4);
        std::memcpy(HostPtr(at), s->pcm.data(), bytes);
    }
    uint32_t& obj = voice[next++ % 8];
    if (!obj) obj = mem::AllocSystem(0x40);
    sound::Voice& v = sound::g_voices[obj];
    v = sound::Voice{};
    v.obj = obj;
    v.tag = sound::kFormatPcm;
    v.channels = s->channels;
    v.bits = 16;
    v.align = uint16_t(2 * s->channels);
    v.rate = s->rate;
    v.data = at;
    v.bytes = v.play_len = v.loop_len = bytes;
    v.volume = std::clamp(volume * g_set.volume, 0.0f, 4.0f);
    v.headroom = 1;
    v.playing = true;
}

std::string g_toast;
std::chrono::steady_clock::time_point g_toast_until;

void Toast(const std::string& text) {
    g_toast = text;
    g_toast_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    LOGR("weapons: %s", text.c_str());
}

// ---- the arsenal: each mod weapon's own rounds, full at each level's start -------------------------------------
struct Rounds {
    uint32_t total = 0;  // the magazine's among them, as the game counts
    uint16_t clip = 0;
};
std::vector<Rounds> g_rounds;  // by weapons::All()'s order

void Refill() {
    const auto& all = weapons::All();
    g_rounds.assign(all.size(), {});
    for (size_t i = 0; i < all.size(); i++) {
        uint32_t mag = all[i]->magazine;
        g_rounds[i] = {mag + all[i]->reserve, uint16_t(std::min(mag, 0xFFFFu))};
    }
}

bool OwnAmmo(const weapons::Weapon& w) { return w.magazine > 0; }

// ---- the weapon drawn -------------------------------------------------------------------------------------------
enum class Phase { Change, Idle, Attack, ReloadA, ReloadB, ReloadC, Reload };

struct Hand {
    int drawn = -1;        // the mod weapon out, in weapons::All()'s order; -1 the game's own
    uint32_t carrier = 0;  // the game weapon its shots go out through
    uint32_t ammo = 0;     // the carrier's ammo, and what it had before the mod weapon's were put in
    Rounds kept;
    uint16_t last_clip = 0;  // to tell a reload, which fills the magazine
    std::shared_ptr<weapons::Weapon> pack;
    Phase phase = Phase::Idle;
    const weapons::Clip* clip = nullptr;
    float t = 0;
    uint32_t state = ~0u;
    int shots = 0;  // shots the wait hook saw since the last tick
    float not_reloading = 0;
};
Hand g_hand;

const weapons::Clip* Clip(const char* name) { return g_hand.pack ? g_hand.pack->model->Find(name) : nullptr; }

void Start(Phase phase, const char* name) {
    const weapons::Clip* c = Clip(name);
    if (!c && phase == Phase::Attack) c = Clip("Attack_Semi");
    g_hand.phase = phase;
    g_hand.clip = c;
    g_hand.t = 0;
    if (!c && phase != Phase::Idle) Start(Phase::Idle, "AttackIdle");
}

// sounds of the clip between two of its times
void ClipSounds(float from, float to) {
    if (!g_hand.pack || !g_hand.clip) return;
    for (const weapons::Event& e : g_hand.pack->events) {
        if (_stricmp(e.clip.c_str(), g_hand.clip->name.c_str()) != 0) continue;
        if (e.time > from && e.time <= to) Play(g_hand.pack->FindSound(e.sound), 1);
        if (from <= 0 && e.time <= 0 && to >= 0) Play(g_hand.pack->FindSound(e.sound), 1);
    }
}

// the mod weapon's rounds out of the carrier, the carrier's own back in. write: the carrier is still the player's
void Stash(bool write) {
    Hand& h = g_hand;
    if (h.drawn < 0) return;
    if (h.ammo && OwnAmmo(*h.pack)) {
        g_rounds[h.drawn] = {R32(h.ammo + kAmmoTotal), G<uint16_t>(h.ammo + kAmmoClip)};
        if (write) {
            W32(h.ammo + kAmmoTotal, h.kept.total);
            G<uint16_t>(h.ammo + kAmmoClip) = h.kept.clip;
        }
    }
    h.drawn = -1;
    h.carrier = 0;
    h.ammo = 0;
    h.pack = nullptr;
}

// the mod weapon i out on the game weapon in hand
void Draw(int i, uint32_t weapon) {
    Hand& h = g_hand;
    Stash(true);
    const auto& all = weapons::All();
    h.drawn = i;
    h.pack = all[i];
    h.carrier = weapon;
    h.ammo = R32(weapon + kWeaponAmmo);
    if (h.ammo && OwnAmmo(*h.pack)) {
        h.kept = {R32(h.ammo + kAmmoTotal), G<uint16_t>(h.ammo + kAmmoClip)};
        W32(h.ammo + kAmmoTotal, g_rounds[i].total);
        G<uint16_t>(h.ammo + kAmmoClip) = g_rounds[i].clip;
    }
    h.last_clip = h.ammo ? G<uint16_t>(h.ammo + kAmmoClip) : 0;
    h.state = R32(weapon + kWeaponState);
    Start(Phase::Change, "Change");
    ClipSounds(-1, 0);
    char text[96];
    if (OwnAmmo(*h.pack)) std::snprintf(text, sizeof text, "%s  %u/%u", h.pack->name.c_str(), g_rounds[i].clip,
                                        g_rounds[i].total - std::min<uint32_t>(g_rounds[i].total, g_rounds[i].clip));
    else std::snprintf(text, sizeof text, "%s", h.pack->name.c_str());
    Toast(text);
}

// a reload fills the magazine to the game weapon's size: it holds the mod weapon's at most, the rest stays in reserve
void HoldMagazine() {
    Hand& h = g_hand;
    if (h.drawn < 0 || !h.ammo || !OwnAmmo(*h.pack)) return;
    uint16_t& clip = G<uint16_t>(h.ammo + kAmmoClip);
    uint32_t& total = G<uint32_t>(h.ammo + kAmmoTotal);
    uint32_t most = h.pack->magazine + h.pack->reserve;
    if (total > most) total = most;  // pickups fill the reserve, no further
    if (clip > h.last_clip) clip = uint16_t(std::min<uint32_t>({h.pack->magazine, total, 0xFFFFu}));
    if (clip > total) clip = uint16_t(total);
    h.last_clip = clip;
}

void Step(float dt, bool reloading) {
    Hand& h = g_hand;
    if (reloading) h.not_reloading = 0;
    else h.not_reloading += dt;
    bool has_abc = Clip("ReloadA") && Clip("ReloadB");
    bool in_reload = h.phase == Phase::Reload || h.phase == Phase::ReloadA || h.phase == Phase::ReloadB ||
                     h.phase == Phase::ReloadC;
    if (reloading && !in_reload && h.phase != Phase::Change) {
        if (has_abc) Start(Phase::ReloadA, "ReloadA");
        else Start(Phase::Reload, "Reload");
        ClipSounds(-1, 0);
    }
    if (h.shots > 0 && !in_reload && h.phase != Phase::Change) {
        Start(Phase::Attack, "Attack");
        if (g_set.fire_sound && h.pack) Play(h.pack->FindSound(h.pack->fire_sound), h.pack->fire_volume);
        ClipSounds(-1, 0);
    }
    h.shots = 0;
    float before = h.t;
    h.t += dt;
    ClipSounds(before, h.t);
    float length = h.clip ? h.clip->duration : 0;
    bool ended = h.t >= length;
    switch (h.phase) {
        case Phase::Idle:
            if (h.clip && length > 0) h.t = std::fmod(h.t, length);
            break;
        case Phase::ReloadA:
            if (ended) Start(Phase::ReloadB, "ReloadB");
            break;
        case Phase::ReloadB:
            // a shell a loop while the game still reloads
            if (ended) {
                if (h.not_reloading > 0.1f) Start(Phase::ReloadC, "ReloadC");
                else Start(Phase::ReloadB, "ReloadB");
                ClipSounds(-1, 0);
            }
            break;
        case Phase::Reload:
            // the game's reload may end before the clip: the clip goes with it
            if (ended || h.not_reloading > 0.25f) Start(Phase::Idle, "AttackIdle");
            break;
        default:
            if (ended) Start(Phase::Idle, "AttackIdle");
            break;
    }
}

bool Pressed(int key, bool& held) {
    bool down = key > 0 && (GetAsyncKeyState(key) & 0x8000);
    bool press = down && !held;
    held = down;
    return press;
}

// next, previous and put away
void Keys(uint32_t weapon) {
    static bool held_next = false, held_prev = false, held_holster = false;
    bool focus = GetForegroundWindow() == HWND(app::Window());
    bool next = Pressed(g_set.next_key, held_next) && focus;
    bool prev = Pressed(g_set.prev_key, held_prev) && focus;
    bool holster = Pressed(g_set.holster_key, held_holster) && focus;
    if (holster && g_hand.drawn >= 0) {
        Stash(true);
        Toast("GAME WEAPON");
        return;
    }
    if (!(next || prev) || !weapon) return;
    int n = int(weapons::All().size());
    int at = g_hand.drawn < 0 ? (next ? 0 : n - 1) : ((g_hand.drawn + (next ? 1 : -1)) % n + n) % n;
    Draw(at, weapon);
}

float Seconds() {
    using clock = std::chrono::steady_clock;
    static clock::time_point last = clock::now();
    auto now = clock::now();
    float dt = std::chrono::duration<float>(now - last).count();
    last = now;
    return std::clamp(dt, 0.0f, 0.1f);
}

// a new level: the carrier went with the old one, the mod weapons are full again
void WatchLevel() {
    static uint32_t world = 0;
    static bool playing = false;
    uint32_t now = R32(kWorld);
    bool in_play = InPlay();
    if (now != world || (in_play && !playing)) {
        if (now != world || g_rounds.size() != weapons::All().size()) {
            Stash(false);
            Refill();
        }
        world = now;
    }
    playing = in_play;
}

}  // namespace

// The first person list is about to be drawn: true when a mod weapon draws instead
bool BeginGunList() {
    Load();
    float dt = Seconds();
    if (weapons::All().empty()) return false;
    WatchLevel();
    if (!InPlay()) return false;
    uint32_t player = Player();
    uint32_t weapon = R32(player + kPlayerWeapon);
    if (weapon && R32(weapon + kWeaponOwner) != player) weapon = 0;
    Hand& h = g_hand;
    // the game weapon changed under it: put away, the carrier's ammo back while the player still has it
    if (h.drawn >= 0 && weapon != h.carrier) Stash(R32(h.carrier + kWeaponOwner) == player);
    Keys(weapon);
    if (h.drawn < 0) return false;
    uint32_t state = R32(weapon + kWeaponState);
    if (state != h.state) {
        if (g_set.log_states) LOGR("weapons: state %u -> %u (%s)", h.state, state, h.pack->id.c_str());
        if (g_set.change_states.count(state) && h.phase != Phase::Change) {
            Start(Phase::Change, "Change");
            ClipSounds(-1, 0);
        }
        h.state = state;
    }
    HoldMagazine();
    Step(dt, g_set.reload_states.count(state) > 0);
    return true;
}

// after the game's list: the mod weapon's model
void EndGunList() {
    Hand& h = g_hand;
    if (!h.pack) return;
    float zoom = G<float>(Player() + kPlayerZoom);
    if (h.pack->hide_when_aiming && zoom >= g_set.aim_hide_zoom) return;
    weapons::Pose pose;
    weapons::PoseClip(*h.pack->model, h.clip, h.t, pose);
    weapons::Frame f;
    f.model = h.pack->model;
    weapons::Skin(*f.model, pose, g_set.mirror, f.verts);
    // the gun's view: the mod's, moved by as much as the viewmodel setting moves the game's
    float h43 = std::clamp(g_set.fov + float(int(game::Opt().viewmodel_fov) - 70), 40.0f, 150.0f);
    float tan_v = std::tan(h43 * 3.14159265f / 360) * 0.75f;
    constexpr float kNear = 0.01f, kFar = 20.0f;
    f.projection[0] = 1 / tan_v;
    f.projection[1] = 0;
    f.projection[2] = kFar / (kFar - kNear);
    f.projection[3] = -kFar * kNear / (kFar - kNear);
    float l[3] = {0.35f, 0.8f, -0.5f};
    float n = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
    f.light[0] = l[0] / n;
    f.light[1] = l[1] / n;
    f.light[2] = l[2] / n;
    f.light[3] = 0.45f;
    d3d::DrawWeaponModel(weapons::Submit(std::move(f)));
}

// the wait between shots was set for this weapon: a shot
void Shot(uint32_t weapon) {
    if (g_hand.drawn >= 0 && weapon == g_hand.carrier) g_hand.shots++;
}

// times the rate of fire of this weapon, 1 unless a mod weapon is out on it
float FireRate(uint32_t weapon) {
    return g_hand.drawn >= 0 && weapon == g_hand.carrier ? g_hand.pack->fire_rate : 1.0f;
}

// times the damage of the player's hits, 1 unless a mod weapon is out
float Damage() { return g_hand.drawn >= 0 ? g_hand.pack->damage : 1.0f; }

// a line for the overlay while it lasts
std::string ToastText() {
    if (g_toast.empty() || std::chrono::steady_clock::now() > g_toast_until) return {};
    return g_toast;
}

}  // namespace weapons_mod
