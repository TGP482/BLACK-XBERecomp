// The camera's pass for TAA and FSR: from where the frame's 2D overlay pass gives the scene its targets back to just before
// the post effects, the camera handed over where ambient occlusion reads it
#include "common/options.h"
#include "d3d/motion.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

constexpr uint32_t kTransforms = 0x27BFF8;  // the renderer's transform cache: 64 byte matrices by type from +0xC60
constexpr uint32_t kViewTransform = 0xC60;  // type 0, set by the camera begin update 0x2B830
constexpr uint32_t kProjection = 0x297720;  // camera to screen, written only by that update

}  // namespace

// after 0x1EC010 set the scene's targets again
void SceneBegin(X86Context&, uint8_t*) {
    if (game::Temporal()) d3d::SceneBegin();
}

// before list 2, the alpha blended meshes
void SceneCamera(X86Context&, uint8_t*) {
    if (game::Temporal()) d3d::SceneCamera(&G<float>(R32(kTransforms) + kViewTransform), &G<float>(kProjection));
}

// before the post chain 0x178C80
void SceneEnd(X86Context&, uint8_t*) {
    if (game::Temporal()) d3d::SceneEnd();
}
