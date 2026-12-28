// The last checkpoint of a mission is kept on disk, one for each mission and difficulty, so a mission begun again
// after a quit goes on from it. The game only kept it in memory until the mission was left. Restarting or finishing
// the mission drops it, a new profile drops them all.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "common/translations.h"
#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
namespace fs = std::filesystem;

namespace {

constexpr char kFolder[] = "T:\\checkpoints";  // the title's own data, beside its saves
constexpr uint32_t kVersion = 1;

constexpr uint32_t kGameMission = 0x2020C;  // byte
constexpr uint32_t kGameDifficulty = 0x2014C;
constexpr uint32_t kMissionState = 0x20F78;  // kGameState in a mission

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

constexpr uint32_t kQuitWarning = 0x66427585;  // FE_QUITWARNING

// the file
struct Checkpoint {
    uint32_t version;
    uint32_t unit;
    uint32_t guns;
    uint32_t time;
    uint8_t stats[16];
    uint8_t respawn[kRespawnOwned];
    uint8_t owned[256];
    uint64_t objectives[kMostObjectives];  // state and progress
};
Checkpoint g_kept;
bool g_resuming = false;  // g_kept goes in once the level's data is loaded

std::string File() {
    uint32_t game = R32(kGame);
    char path[64];
    std::snprintf(path, sizeof(path), "%s\\%u_%u.bin", kFolder, G<uint8_t>(game + kGameMission),
                  R32(game + kGameDifficulty));
    return ResolvePath(path, 0);
}

uint32_t GunCount() { return G<uint8_t>(R32(R32(kGunTable)) + kGunCount); }

uint32_t ObjectiveCount() { return std::min(R32(R32(kWorld) + kWorldObjectives + 4), kMostObjectives); }

bool Read(Checkpoint& c) {
    std::ifstream in(File(), std::ios::binary);
    return in.read(reinterpret_cast<char*>(&c), sizeof(c)) && c.version == kVersion && c.guns == GunCount();
}

// under another name first, so a crash never leaves half a file
bool Write(const Checkpoint& c) {
    fs::path file = File();
    fs::path fresh = file;
    fresh += ".tmp";
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    std::ofstream out(fresh, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&c), sizeof(c));
    out.close();
    if (!out) return false;
    fs::rename(fresh, file, error);
    return !error;
}

void Save() {
    Checkpoint c = {};
    uint32_t respawn = R32(kWorld) + kWorldRespawn;
    c.version = kVersion;
    c.unit = R32(kCheckpointUnit);
    c.guns = GunCount();
    c.time = R32(kMissionTime);
    std::memcpy(c.stats, HostPtr(kMissionStats), sizeof(c.stats));
    std::memcpy(c.respawn, HostPtr(respawn), sizeof(c.respawn));
    std::memcpy(c.owned, HostPtr(R32(respawn + kRespawnOwned)), c.guns);
    for (uint32_t i = 0; i < ObjectiveCount(); i++) {
        c.objectives[i] = R64(R32(kKeptObjectives) + i * kObjectiveSize + kObjectiveState);
    }
    if (Write(c)) LOGR("checkpoint: unit %u saved", c.unit);
    else LOGE("checkpoint: unit %u not saved to %s", c.unit, File().c_str());
}

}  // namespace

// the checkpoint reached
X86_EXTERN_FUNC(__imp__sub_001C8D20);
X86_FUNC(sub_001C8D20) {
    __imp__sub_001C8D20(ctx, base);
    uint32_t game = R32(kGame);
    if (R32(game + kGameState) == game + kMissionState) Save();
}

// a mission entered from the menu, after the game forgets the checkpoint of the one before
void ResumeCheckpoint(X86Context&, uint8_t*) {
    g_resuming = Read(g_kept);
    if (!g_resuming) return;
    G<uint8_t>(kHasCheckpoint) = 1;
    W32(kCheckpointUnit, g_kept.unit);
    W32(kAllowContinue, 1);
    G<uint8_t>(R32(kGame) + kGameUnit) = uint8_t(g_kept.unit);
    LOGR("checkpoint: resumed at unit %u", g_kept.unit);
}

// ebp the world, its objectives loaded and the player not made yet
void RestoreCheckpoint(X86Context& ctx, uint8_t*) {
    if (!g_resuming) return;
    g_resuming = false;
    uint32_t respawn = ctx.ebp + kWorldRespawn;
    W32(kMissionTime, g_kept.time);
    std::memcpy(HostPtr(kMissionStats), g_kept.stats, sizeof(g_kept.stats));
    std::memcpy(HostPtr(respawn), g_kept.respawn, sizeof(g_kept.respawn));
    std::memcpy(HostPtr(R32(respawn + kRespawnOwned)), g_kept.owned, g_kept.guns);
    // the game copies whole entries back, so each needs its definition too
    uint32_t from = R32(ctx.ebp + kWorldObjectives);
    uint32_t to = R32(kKeptObjectives);
    for (uint32_t i = 0; i < ObjectiveCount(); i++) {
        W32(to + i * kObjectiveSize, R32(from + i * kObjectiveSize));
        W64(to + i * kObjectiveSize + kObjectiveState, g_kept.objectives[i]);
    }
}

// the mission is restarted or finished
void DropCheckpoint(X86Context&, uint8_t*) {
    std::error_code error;
    fs::remove(File(), error);
}

// a new profile takes the place of the old one
void DropCheckpoints(X86Context&, uint8_t*) {
    std::error_code error;
    fs::remove_all(ResolvePath(kFolder, 0), error);
}

namespace game {

// prompts.cpp's string lookup: quitting no longer loses the checkpoint; 0 for none
uint32_t QuitText(uint32_t id) {
    if (id != kQuitWarning || !G<uint8_t>(kHasCheckpoint)) return 0;
    const char* text = "Progress since the last checkpoint will be lost!  are you sure you want to quit?";
    return flash::Text(app::Ui(text, false).c_str());
}

}  // namespace game
