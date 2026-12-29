// The silver Uzi and MAC-10 came with the Uzi's suppressed shot as their normal one. They take their sounds from the
// plain gun's file, where the rest of the sounds are the same.
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

// file names, as the game packs them
constexpr uint64_t kSilverUzi = 0x544615233DB80000;    // BG1_SM5
constexpr uint64_t kSilverMac10 = 0x54461434D2900000;  // BG1_MC5

// first person gun
constexpr uint32_t kSlots = 0x08;  // two, one loads while the other plays
constexpr uint32_t kSlotSize = 0x38;
constexpr uint32_t kLoadedFile = 0x78;
constexpr uint32_t kLoadingSlot = 0x80;
constexpr uint32_t kFolder = 0x84;

// gun file
constexpr uint32_t kNames = 0x18;  // bytes: both shots' names, then its own
constexpr uint32_t kOwnName = 0x10;
constexpr uint32_t kSounds = 0x38;  // normal shot, suppressed shot, sound bank, up to the file's end
constexpr uint32_t kSoundRoom = 0x14000;

}  // namespace

// edi the first person gun, its file just loaded
void SilverGunSounds(X86Context& ctx, uint8_t*) {
    uint32_t gun = ctx.edi;
    uint32_t file = R32(gun + kLoadedFile);
    uint64_t name = G<uint64_t>(file + kOwnName);
    if (name != kSilverUzi && name != kSilverMac10) return;

    std::string path = "D:\\";
    path += static_cast<const char*>(HostPtr(gun + kFolder));
    path += name == kSilverUzi ? "bg1_smg.db" : "bg1_sm3.db";
    std::vector<uint8_t> plain;
    uint32_t sounds[3] = {};
    if (ReadGameFile(path, plain) && plain.size() >= kSounds + sizeof(sounds))
        std::memcpy(sounds, plain.data() + kSounds, sizeof(sounds));
    if (!sounds[0] || sounds[0] > plain.size() || plain.size() - sounds[0] > kSoundRoom) {
        LOGE("gun sounds: %s not usable", path.c_str());
        return;
    }

    static const uint32_t room = mem::AllocSystem(2 * kSoundRoom, 128);
    uint32_t slot = (R32(gun + kLoadingSlot) - gun - kSlots) / kSlotSize;
    uint32_t at = room + slot * kSoundRoom;
    std::memcpy(HostPtr(at), plain.data() + sounds[0], plain.size() - sounds[0]);
    std::memcpy(HostPtr(file), plain.data(), kNames);
    for (uint32_t i = 0; i < 3; i++) W32(file + kSounds + i * 4, at + sounds[i] - sounds[0]);
}
