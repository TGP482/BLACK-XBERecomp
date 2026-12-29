// Sprint: a burst of speed that runs out and comes back with rest. The gun is carried part way through the game's own
// animation of putting it away
#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>

#include "common/options.h"
#include "game/gun.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

// player's controller
constexpr uint32_t kControllerCrouch = 0x40;
constexpr uint32_t kControllerFire = 0x41;
constexpr uint32_t kControllerAim = 0x45;
constexpr uint32_t kControllerPlayer = 0x8C;
constexpr uint32_t kControllerPad = 0xA8;
// pad: +0xC its inputs
constexpr uint32_t kPadInputs = 0x0C;
constexpr uint32_t kInputBlack = 0x44 + 20 * 4;  // the one button the game leaves unused in play

// player
constexpr uint32_t kPlayerView = 0xD0;  // what the camera copies: left, up, forward, the eye
constexpr uint32_t kPlayerWeapon = 0x29C;
constexpr uint32_t kPlayerSpeed = 0x2D8;  // how fast it really moves, 0 against a wall
constexpr uint32_t kPlayerAnimation = 0x328;
constexpr uint32_t kPlayerState = 0x384;
constexpr uint32_t kNoView = 2;  // in this state the game leaves the view as it was
constexpr uint32_t kPlayerGunMatrix = 0x420;  // in the view: x left, y up, z forward
constexpr uint32_t kWeaponState = 0xD8;       // 0 when nothing is going on, its id is at +0
// animation controller: +0 its character
constexpr uint32_t kAnimationClip = 0x54;
constexpr uint32_t kAnimationName = 0x5C;  // of the one that plays
constexpr uint32_t kAnimationRule = 0x90;  // what may follow it, +0 its kind
constexpr uint32_t kKindMoving = 2;        // 1 standing
constexpr uint32_t kPutAway = 7;           // a weapon's request, 0 none
// what plays the clip, in 60ths of a second
constexpr uint32_t kClipTime = 0x14;
constexpr uint32_t kClipLastTime = 0x18;
constexpr uint32_t kClipLength = 0x1C;
constexpr uint32_t kClipBlends = 0x88;     // the last eight clips it left, 40 bytes each
constexpr uint32_t kClipNextBlend = 0x1C8;  // the one written next
constexpr uint32_t kBlendDelay = 0x10;
constexpr uint32_t kBlendTime = 0x14;
constexpr uint32_t kBlendStart = 0x20;

constexpr float kLongest = 7.0f;   // seconds from fully rested
constexpr float kShortest = 1.0f;  // rested this long before the next one, a second of rest buys a second
constexpr float kSpeed = 1.5f;     // times running
constexpr float kSideways = 0.667f;
constexpr float kForward = 105.0f / 127.0f;  // the stick has to be pushed this far ahead

// where in its animation each gun is held, by weapon id
constexpr float kCarry[] = {
    4,   // DC3 Elite
    16,  // Spaz
    18,  // Walther 2000
    12,  // Uzi
    18,  // G36C
    24,  // AK47
    34,  // RPG
    12,  // M203
    4,   // Mac 10
    16,  // P90
    34,  // M249
    14,  // Magnum
    30,  // M16A2
    14,  // Remington
    10,  // Glock
    12,  // MP5
    30,  // M16A2 with the M203
};

constexpr uint32_t kM249 = 10;
constexpr float kSwitchTime = 0.3f;  // to lower a gun, to raise it and until it fires again
constexpr float kHeavySwitchTime = 0.4f;

// two guns whose left hand lets go early in it: both hands stay on and lower the gun this much further
constexpr uint32_t kElite = 0;
constexpr uint32_t kMac10 = 8;
constexpr float kLowPitch = 12;  // degrees down
constexpr float kLowYaw = 20;    // to the left
constexpr float kLowSide = 0.03f;
constexpr float kLowDrop = 0.04f;

constexpr float kStride = 0.7f;  // seconds for a step with each foot
constexpr float kSpeedEase = 10;  // a second
constexpr float kEyeSide = 0.17f;  // metres the eye moves each way
constexpr float kEyeLift = 0.08f;

// the game's sway of a running gun, five times over
constexpr float kGunSide = 0.018f;
constexpr float kGunLift = 0.01f;
constexpr float kGunYaw = 2;  // degrees
constexpr float kGunPitch = 1.5f;

static bool g_sprinting;
static bool g_asked;     // SprintInput ran this frame, it does not in scripted scenes
static bool g_released;  // the button came up since the last start
static float g_left = kLongest;
static float g_lowered;  // 0 the gun is up, 1 all the way down
static float g_stride;   // 0 to 1
static float g_top_speed = 1;
static float g_speed;    // the player's own, smoothed
static float g_pace;     // that out of the top one: the steps and the shake go with it
static bool g_carried;   // the put away animation plays for us
static bool g_blend;     // the next animation to start blends in
static float g_blended;  // 0 to 1, how far the put away one has
static bool g_raising;   // the one after it has just started
static float g_no_fire;  // seconds until the gun fires again
static uint32_t g_idle_rule;

bool sprint::Carrying() { return g_lowered > 0; }

static float Ease(float t) { return t * t * (3 - 2 * t); }
static float Low() { return Ease(g_lowered); }

static uint32_t WeaponId() {
    uint32_t weapon = R32(Player() + kPlayerWeapon);
    uint32_t id = weapon ? G<uint8_t>(weapon) : 0;
    return id < std::size(kCarry) ? id : 0;
}

static float CarryLength() { return kCarry[WeaponId()]; }
static float SwitchTime() { return WeaponId() == kM249 ? kHeavySwitchTime : kSwitchTime; }

// The player's move, esi the controller. xmm0 top speed, esp+0xC and esp+0x10 the speeds sideways and ahead,
// ebp+8 the stick ahead
void SprintInput(X86Context& ctx, uint8_t*) {
    uint32_t c = ctx.esi;
    uint32_t weapon = R32(R32(c + kControllerPlayer) + kPlayerWeapon);
    bool busy = G<uint8_t>(c + kControllerCrouch) || G<uint8_t>(c + kControllerFire) ||
                G<uint8_t>(c + kControllerAim) || !weapon || R32(weapon + kWeaponState) || lean::Leaning();
    bool able = game::Opt().sprint && !busy && G<float>(ctx.ebp + 8) >= kForward;
    bool held = G<float>(R32(R32(c + kControllerPad) + kPadInputs) + kInputBlack) > 0.1f;
    if (!held) g_released = true;
    if (g_sprinting) {
        g_sprinting = able && g_left > 0;
    } else if (able && held && g_released && g_left >= kShortest) {
        g_sprinting = true;
        g_released = false;
    }
    g_asked = true;
    // held through the wait it fires right after
    if (g_no_fire > 0) G<uint8_t>(c + kControllerFire) = 0;
    if (!g_sprinting) return;
    float speed = ctx.xmm[0].f[0] * kSpeed;
    ctx.xmm[0].f[0] = speed;
    g_top_speed = speed;
    G<float>(ctx.esp + 0x10) = speed;
    G<float>(ctx.esp + 0xC) = speed * kSideways;
}

static void UpdateSprint(uint32_t player, float dt) {
    g_sprinting = g_sprinting && g_asked;
    g_asked = false;
    g_left = std::clamp(g_left + (g_sprinting ? -dt : dt), 0.0f, kLongest);
    float step = dt / SwitchTime();
    g_no_fire = g_sprinting ? SwitchTime() : std::max(g_no_fire - dt, 0.0f);
    g_lowered = std::clamp(g_lowered + (g_sprinting && g_carried ? step : -step), 0.0f, 1.0f);
    g_blended = std::min(g_blended + step, 1.0f);
    if (dt <= 0) return;  // the game has no speed for a paused frame
    float speed = std::min(G<float>(player + kPlayerSpeed), g_top_speed * 4);
    g_speed += (speed - g_speed) * (1 - std::exp(-kSpeedEase * dt));
    g_pace = std::min(g_speed / g_top_speed, 1.0f);
    // from a quarter in the eye leaves its middle, a step to the wrong side first would look like a stumble
    g_stride = g_lowered > 0 ? std::fmod(g_stride + dt / kStride * g_pace, 1.0f) : 0.25f;
}

static bool PutAwayPlays(uint32_t animation) {
    std::string_view name = &G<char>(animation + kAnimationName);
    return name.ends_with("_103") || name.ends_with("_174");  // 174 with an empty magazine
}

// esi a character, eax the request of its weapon
void SprintAnimation(X86Context& ctx, uint8_t*) {
    if (ctx.esi != Player()) return;
    uint32_t animation = R32(ctx.esi + kPlayerAnimation);
    uint32_t weapon = R32(ctx.esi + kPlayerWeapon);
    uint32_t rule = R32(animation + kAnimationRule);
    bool ready = weapon && !R32(weapon + kWeaponState) && !R32(ctx.eax);
    if (!g_carried && g_sprinting && ready && rule && R32(rule) <= kKindMoving) {
        g_carried = true;
        g_blend = true;
        g_blended = 0;
        g_idle_rule = rule;
    }
    if (!g_carried) return;
    if (ready && g_sprinting) {
        static const uint32_t request = mem::AllocSystem(0x14);
        W32(request, kPutAway);
        ctx.eax = request;
        return;
    }
    g_carried = false;
    // changing weapons goes on from here, anything else has to be let in: nothing follows this animation by itself
    if (R32(ctx.eax) == kPutAway || !PutAwayPlays(animation)) return;
    W32(animation + kAnimationRule, g_idle_rule);
    uint32_t clip = R32(animation + kAnimationClip);
    G<float>(clip + kClipLength) = G<float>(clip + kClipTime) + 1;  // it stays put as it blends out
    g_blend = true;
}

// ebp an animation controller about to start an animation, al set to blend it in
void SprintBlend(X86Context& ctx, uint8_t*) {
    if (!g_blend || R32(ctx.ebp) != Player()) return;
    ctx.eax |= 1;
    g_blend = false;
    g_raising = !g_carried;
}

// Holds the put away clip where the gun is carried and blends to it straight from the last one. Played through, it
// starts slowly and stops half way.
// esi an animation controller, edx its clip, esp+0 the time it is about to move on by
void SprintClip(X86Context& ctx, uint8_t*) {
    if (R32(ctx.esi) != Player()) return;
    uint32_t blend = ctx.edx + kClipBlends + ((G<uint16_t>(ctx.edx + kClipNextBlend) + 7) & 7) * 40;
    if (g_raising) G<float>(blend + kBlendTime) = SwitchTime() * 60;
    g_raising = false;
    if (!g_carried || !PutAwayPlays(ctx.esi)) return;
    float hold = CarryLength();
    G<float>(ctx.edx + kClipTime) = hold;
    G<float>(ctx.edx + kClipLastTime) = hold;
    G<float>(ctx.esp) = 0;
    // the share of the new clip is its time past the start, over a blend of 1
    G<float>(blend + kBlendDelay) = 0;
    G<float>(blend + kBlendTime) = 1;
    G<float>(blend + kBlendStart) = hold - Ease(g_blended);
}

// The eye moves with the steps and the gun with it. The view is made anew each frame, so nothing adds up
static void ShakeView(uint32_t player, float low, float swing) {
    if (R32(player + kPlayerState) == kNoView) return;
    const float* left = &G<float>(player + kPlayerView);
    float* eye = &G<float>(player + kPlayerView + 48);
    float lift = std::cos(g_stride * 12.566371f + 1.87f) * g_pace;  // it drops a little after the gun does
    for (int i = 0; i < 3; i++) eye[i] -= left[i] * kEyeSide * swing * low;
    eye[1] += kEyeLift * lift * low;
}

// ebx the player, the gun's matrix just made
void SprintGun(X86Context& ctx, uint8_t*) {
    UpdateSprint(ctx.ebx, G<float>(R32(kWorld) + kTimerDt));
    if (g_lowered <= 0) return;
    float low = Low();
    float swing = std::cos(g_stride * 6.2831853f) * g_pace;
    float bounce = std::cos(g_stride * 12.566371f) * g_pace;  // twice a stride, lowest at both ends of the swing
    ShakeView(ctx.ebx, low, swing);
    const float grip[3] = {-0.1f, -0.15f, 0.35f};  // turns about this point, metres from the eye
    uint32_t id = WeaponId();
    float further = id == kElite || id == kMac10 ? 1.0f : 0.0f;
    float pitch = kLowPitch * further + kGunPitch * bounce;
    float yaw = kLowYaw * further - kGunYaw * swing;
    const float move[3] = {kLowSide * further - kGunSide * swing, -kLowDrop * further - kGunLift * bounce, 0};
    for (uint32_t row = 0; row < 4; row++) {
        float* v = &G<float>(ctx.ebx + kPlayerGunMatrix + row * 16);
        bool position = row == 3;
        for (int i = 0; position && i < 3; i++) v[i] -= grip[i];
        Turn(v[1], v[2], pitch * low);
        Turn(v[2], v[0], yaw * low);
        for (int i = 0; position && i < 3; i++) v[i] += grip[i] + move[i] * low;
    }
}
