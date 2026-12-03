#pragma once
#include <cstdint>

// A weapon pack's model reaches the renderer as a clear with a flag no D3DCLEAR value uses, like the ambient
// occlusion pass, so the render thread draws it in order with the game's draws. Its one rect carries the frame's
// id for weapons::Take
namespace gpu {
constexpr uint32_t kClearWeaponModel = 0x200;
}  // namespace gpu

namespace d3d {
// the game's draws are dropped while set: the first person list the weapon pack replaces
void SkipDraws(bool skip);
// draws weapons::Take(id) over the current target
void DrawWeaponModel(uint64_t id);
}  // namespace d3d
