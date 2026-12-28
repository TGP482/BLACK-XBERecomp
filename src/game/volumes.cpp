// The sound and music volumes come back with the profile. The game writes them to its save, but its load skips them
// and a change of only the volumes does not start an autosave, so they went back to full at every start.
// The voices get a volume of their own.
#include <algorithm>
#include <cmath>

#include "common/options.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

constexpr uint32_t kProfile = 0x2D1984;
constexpr uint32_t kProfileSettings = 0x20;
constexpr uint32_t kGameSettings = 0x2014C;
// settings, floats 0 to 1
constexpr uint32_t kSoundVolume = 0x10;
constexpr uint32_t kMusicVolume = 0x14;

// a playing sound's group, a byte
constexpr uint32_t kSoundGroup = 0x2E;
constexpr uint8_t kSpeech = 9;  // the team and the radio
constexpr uint8_t kEnemySpeech = 10;

void CopyVolumes(uint32_t to, uint32_t from) {
    W32(to + kSoundVolume, R32(from + kSoundVolume));
    W32(to + kMusicVolume, R32(from + kMusicVolume));
}

}  // namespace

// eax the game, ebp the profile it takes its settings from
void LoadVolumes(X86Context& ctx, uint8_t*) { CopyVolumes(ctx.eax + kGameSettings, ctx.ebp + kProfileSettings); }

// edi the copy of the saved settings the game checks for changes, its volumes overwritten with the ones in use
void SavedVolumes(X86Context& ctx, uint8_t*) { CopyVolumes(ctx.edi, R32(kProfile) + kProfileSettings); }

// esi a playing sound, xmm2 its volume
void VoiceVolume(X86Context& ctx, uint8_t*) {
    uint8_t group = G<uint8_t>(ctx.esi + kSoundGroup);
    if (group != kSpeech && group != kEnemySpeech) return;
    float volume = float(std::min(game::Opt().voice_volume, 100u)) / 100.0f;
    // the curve of the game's own volumes (0x1484F0)
    ctx.xmm[2].f[0] *= volume * std::pow(10.0f, volume - 1);
}
