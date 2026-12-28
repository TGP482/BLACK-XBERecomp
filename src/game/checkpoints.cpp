// The last save, one a profile: the mission begun last, its checkpoint once it has one, or the next mission after one
// is finished. The game only kept a checkpoint in memory until the mission was left. The title menu's continue mission
// loads the save, or the furthest mission without one. Load mission (exit_menu.cpp) picks a mission as continue did.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "common/translations.h"
#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
using flash::Member;
namespace fs = std::filesystem;

namespace {

constexpr char kFile[] = "T:\\checkpoint.bin";  // the title's own data, beside its saves
constexpr uint32_t kVersion = 2;
constexpr uint32_t kNotBegun = 0;  // a save's unit: the mission starts with its briefing
constexpr uint32_t kFirstUnit = 1;

// game object
constexpr uint32_t kGameMission = 0x2020C;  // byte
constexpr uint32_t kGameStage = 0x2020E;    // byte, 1 in every mission
constexpr uint32_t kGameDifficulty = 0x2014C;
constexpr uint32_t kMissionState = 0x20F78;  // kGameState in a mission

constexpr uint32_t kNextState = 0x2D0D68;
constexpr uint32_t kEnterNextState = 0x20DDD0;  // cdecl (film skipped)
constexpr uint32_t kSetTargetText = 0x11C3C0;   // the loading screen's objectives target

constexpr uint32_t kMissionOrder = 0x288648;  // the mission numbers in the order they are played, bytes
constexpr uint32_t kMissions = 8;
constexpr uint32_t kUnlocked = 0x2D0D9E;  // profile, a byte for each mission in order
constexpr uint32_t kUnlockedStep = 0x20;
constexpr uint32_t kUnlockedDifficulty = 0x100;

// what the checkpoint itself keeps (0x1C8D20)
constexpr uint32_t kAllowContinue = 0x2EC464;  // the mission failed page has its continue
constexpr uint32_t kMissionTime = 0x2F3BF4;
constexpr uint32_t kMissionStats = 0x2F3C00;
constexpr uint32_t kKeptObjectives = 0x2F3BFC;
constexpr uint32_t kWorldRespawn = 0x3F0;  // the player's guns, ammo and health
constexpr uint32_t kRespawnOwned = 0x50;   // a byte for each gun of the game's table
constexpr uint32_t kGunTable = 0x2D12D0;
constexpr uint32_t kGunCount = 1;  // byte

// the world's objectives: the array and its count; an entry its definition, state and progress
constexpr uint32_t kWorldObjectives = 0x930;
constexpr uint32_t kObjectiveSize = 12;
constexpr uint32_t kObjectiveState = 4;
constexpr uint32_t kMostObjectives = 32;  // no mission has more than 16

// string ids
constexpr uint32_t kLoadMission = 0xA806E723;  // RC_LOADMISSION, exit_menu.cpp's
constexpr uint32_t kQuitWarning = 0x66427585;  // FE_QUITWARNING

// the file; all below guns is a checkpoint's, past the first unit
struct Save {
    uint32_t version;  // 0 for no save
    uint32_t mission;
    uint32_t difficulty;
    uint32_t unit;
    uint32_t guns;
    uint32_t time;
    uint8_t stats[16];
    uint8_t respawn[kRespawnOwned];
    uint8_t owned[256];
    uint64_t objectives[kMostObjectives];  // state and progress
};

bool g_resuming = false;  // the mission being entered goes on from the save's checkpoint

// read once, on the title menu
Save& Kept() {
    static Save save = [] {
        Save read = {};
        std::ifstream in(ResolvePath(kFile, 0), std::ios::binary);
        bool whole = bool(in.read(reinterpret_cast<char*>(&read), sizeof(read)));
        return whole && read.version == kVersion ? read : Save{};
    }();
    return save;
}

// under another name first, so a crash never leaves half a file
void Write() {
    const Save& save = Kept();
    fs::path file = ResolvePath(kFile, 0);
    fs::path fresh = file;
    fresh += ".tmp";
    std::ofstream out(fresh, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&save), sizeof(save));
    out.close();
    std::error_code error;
    if (out) fs::rename(fresh, file, error);
    if (out && !error) LOGR("save: mission %u, difficulty %u, unit %u", save.mission, save.difficulty, save.unit);
    else LOGE("save: %s not written", file.string().c_str());
}

void Drop() {
    Kept() = {};
    std::error_code error;
    fs::remove(ResolvePath(kFile, 0), error);
}

uint32_t Mission() { return G<uint8_t>(R32(kGame) + kGameMission); }
uint32_t Difficulty() { return R32(R32(kGame) + kGameDifficulty); }
uint32_t GunCount() { return G<uint8_t>(R32(R32(kGunTable)) + kGunCount); }
uint32_t ObjectiveCount() { return std::min(R32(R32(kWorld) + kWorldObjectives + 4), kMostObjectives); }

void KeepStart(uint32_t mission, uint32_t unit) {
    Save& save = Kept();
    save = {};
    save.version = kVersion;
    save.mission = mission;
    save.difficulty = Difficulty();
    save.unit = unit;
    Write();
}

void KeepCheckpoint() {
    Save& save = Kept();
    save = {};
    save.version = kVersion;
    save.mission = Mission();
    save.difficulty = Difficulty();
    save.unit = R32(kCheckpointUnit);
    save.guns = GunCount();
    save.time = R32(kMissionTime);
    uint32_t respawn = R32(kWorld) + kWorldRespawn;
    std::memcpy(save.stats, HostPtr(kMissionStats), sizeof(save.stats));
    std::memcpy(save.respawn, HostPtr(respawn), sizeof(save.respawn));
    std::memcpy(save.owned, HostPtr(R32(respawn + kRespawnOwned)), save.guns);
    for (uint32_t i = 0; i < ObjectiveCount(); i++) {
        save.objectives[i] = R64(R32(kKeptObjectives) + i * kObjectiveSize + kObjectiveState);
    }
    Write();
}

bool Unlocked(uint32_t at) {
    return G<uint8_t>(kUnlocked + Difficulty() * kUnlockedDifficulty + at * kUnlockedStep);
}

// for a profile older than the save: its furthest mission, on the difficulty it was left on
Save FurthestMission() {
    uint32_t at = kMissions - 1;
    while (at && !Unlocked(at)) at--;
    Save save = {};
    save.mission = G<uint8_t>(kMissionOrder + at);
    save.difficulty = Difficulty();
    save.unit = kNotBegun;
    return save;
}

bool OnContinueMenu(uint32_t ui) {
    return _stricmp(static_cast<const char*>(HostPtr(ui + kPageName)), "blacktitlemenu") == 0;
}

}  // namespace

// ebp the front end. Continue mission starts the game in place of opening the mission select
void ContinueButton(X86Context& ctx, uint8_t*) {
    if (R32(flash::kPlayerReady) != 1 || !R32(flash::kPlayer) || R32(ctx.ebp + kPageReady) != kPageRunning) return;
    if (!OnContinueMenu(ctx.ebp)) return;
    X86Context saved = ctx;
    uint32_t button = Member(ctx, flash::Level(flash::kMenuLevel), "continueButton");
    if (button && !Member(ctx, button, "actionSelectGameCode")) {
        flash::Set(ctx, button, "actionSelectGameCode", flash::String(ctx, "StartGame"));
        flash::Set(ctx, button, "actionSelectPage", 0);
    }
    ctx = saved;
}

// a profile with no mission finished gets the title menu without continue mission; true gives it the other one
bool HasSave(X86Context&, uint8_t*) { return Kept().version != 0; }

// the pages' StartGame: plays the mission's briefing, then enters it. A mission already begun goes straight in
X86_EXTERN_FUNC(__imp__sub_0020DE00);
X86_FUNC(sub_0020DE00) {
    if (!OnContinueMenu(R32(kUi))) {
        __imp__sub_0020DE00(ctx, base);
        return;
    }
    const Save save = Kept().version ? Kept() : FurthestMission();
    LOGR("save: continue mission %u, difficulty %u, unit %u", save.mission, save.difficulty, save.unit);
    uint32_t game = R32(kGame);
    G<uint8_t>(game + kGameMission) = uint8_t(save.mission);
    G<uint8_t>(game + kGameUnit) = kFirstUnit;
    G<uint8_t>(game + kGameStage) = 1;
    W32(game + kGameDifficulty, save.difficulty);
    g_resuming = save.unit > kFirstUnit && save.guns == GunCount();
    X86Context saved = ctx;
    CallGuest(ctx, kSetTargetText, {});
    ctx = saved;
    if (save.unit == kNotBegun) {
        __imp__sub_0020DE00(ctx, base);
        return;
    }
    W32(kNextState, game + kMissionState);
    CallGuest(ctx, kEnterNextState, {0});
    ctx = saved;
    Return(ctx, 0, 0);
}

// a mission entered from the menu or the mission failed page, after the game forgets the last checkpoint
void EnterMission(X86Context&, uint8_t*) {
    if (!g_resuming) {
        KeepStart(Mission(), kFirstUnit);
        return;
    }
    uint32_t unit = Kept().unit;
    G<uint8_t>(kHasCheckpoint) = 1;
    W32(kCheckpointUnit, unit);
    W32(kAllowContinue, 1);
    G<uint8_t>(R32(kGame) + kGameUnit) = uint8_t(unit);
    LOGR("save: resumed at unit %u", unit);
}

// ebp the world, its objectives loaded and the player not made yet
void RestoreCheckpoint(X86Context& ctx, uint8_t*) {
    if (!g_resuming) return;
    g_resuming = false;
    const Save& save = Kept();
    uint32_t respawn = ctx.ebp + kWorldRespawn;
    W32(kMissionTime, save.time);
    std::memcpy(HostPtr(kMissionStats), save.stats, sizeof(save.stats));
    std::memcpy(HostPtr(respawn), save.respawn, sizeof(save.respawn));
    std::memcpy(HostPtr(R32(respawn + kRespawnOwned)), save.owned, save.guns);
    // the game copies whole entries back, so each needs its definition too
    uint32_t from = R32(ctx.ebp + kWorldObjectives);
    uint32_t to = R32(kKeptObjectives);
    for (uint32_t i = 0; i < ObjectiveCount(); i++) {
        W32(to + i * kObjectiveSize, R32(from + i * kObjectiveSize));
        W64(to + i * kObjectiveSize + kObjectiveState, save.objectives[i]);
    }
}

// the checkpoint reached
X86_EXTERN_FUNC(__imp__sub_001C8D20);
X86_FUNC(sub_001C8D20) {
    __imp__sub_001C8D20(ctx, base);
    uint32_t game = R32(kGame);
    if (R32(game + kGameState) == game + kMissionState) KeepCheckpoint();
}

// from the pause menu; the mission failed page's restart enters the mission again
void MissionRestarted(X86Context&, uint8_t*) { KeepStart(Mission(), kFirstUnit); }

// The next mission's turn, once the profile has this one: the same one again when the next stays locked, for too few
// objectives, and no save after the last
void MissionFinished(X86Context&, uint8_t*) {
    uint32_t at = 0;
    while (at < kMissions && G<uint8_t>(kMissionOrder + at) != Mission()) at++;
    uint32_t next = at + 1;
    if (next >= kMissions) {
        Drop();
        return;
    }
    if (Unlocked(next)) KeepStart(G<uint8_t>(kMissionOrder + next), kNotBegun);
    else KeepStart(Mission(), kFirstUnit);
}

// a new profile takes the place of the old one
void NewProfile(X86Context&, uint8_t*) { Drop(); }

namespace game {

// prompts.cpp's string lookup: load mission, and quitting no longer loses the checkpoint; 0 for none
uint32_t MissionText(uint32_t id) {
    const char* text = nullptr;
    if (id == kLoadMission) text = "load mission";
    if (id == kQuitWarning && G<uint8_t>(kHasCheckpoint)) {
        text = "Progress since the last checkpoint will be lost!  are you sure you want to quit?";
    }
    return text ? flash::Text(app::Ui(text, false).c_str()) : 0;
}

}  // namespace game
