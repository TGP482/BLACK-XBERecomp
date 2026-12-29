#pragma once
// Motion vectors of the camera's pass, for TAA. The title marks the pass with clears no D3DCLEAR value uses: its
// start, its camera once the matrices are set, and its end, where TAA resolves it. The render thread matches each
// draw to last frame's and runs its vertex shader again over that draw's constants
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "gpu/state.h"
#include "gpu/target.h"

namespace gpu {

constexpr uint32_t kClearSceneBegin = 0x200;
constexpr uint32_t kClearSceneCamera = 0x400;  // rects: a MotionCamera
constexpr uint32_t kClearSceneEnd = 0x800;
constexpr uint32_t kClearScene = kClearSceneBegin | kClearSceneCamera | kClearSceneEnd;

// a draw without last frame's position: the resolve reprojects the depth there
constexpr float kNoMotion = 32768.0f;
constexpr uint32_t kTaaPhases = 8;  // Halton 2 and 3 jitter positions before they repeat

// how a motion draw writes its motion, PsoKey::motion
enum : uint32_t {
    kMotionOpaque = 1,
    kMotionBlended = 2,  // only where its alpha is over half
    kMotionHidden = 3,   // jittered, its motion not written
};

// the camera's matrices as SetTransform takes them, row vectors
struct MotionCamera {
    float view[16] = {};
    float proj[16] = {};
};
constexpr uint32_t kCameraRects = sizeof(MotionCamera) / 16;

// a motion draw's b3; its b2 is last frame's upload of the same draw's vertex program constants
struct MotionConstants {
    float wvp[16];  // fixed function's, last frame's
    float opt[4];   // 1 with last frame's constants, the jitter in clip space x and y
};

// TAA's b1: the jitter in uv and a reset, the depth to view space as ambient occlusion has it, view space to last
// frame's clip space
struct TaaConstants {
    float opt[4];
    float proj[4];
    float zp[4];
    float back[16];
};

// the camera's pass as a renderer follows it: its colour surface, cameras and jitter
struct ScenePass {
    bool open = false;
    uint32_t rt = 0;
    MotionCamera camera;
    MotionCamera last;
    bool has_camera = false;
    bool has_last = false;
    uint64_t begun = 0;             // presents at the last begin
    uint64_t flushed = UINT64_MAX;  // presents at the last flush that reused that frame's constant uploads
    uint32_t jitters = 0;
    float jitter[2] = {};  // host pixels the pass's draws are offset by
    float share[2] = {};   // the same out of the pass's size
    std::vector<uint32_t> depth_copies;  // copies made of its depth, which has the jitter in it
    // opens the pass with the next of phases jitters; true when last frame's draws can be matched: the pass before
    // was the frame before, which never flushed
    bool Begin(uint32_t rt_data, const TargetBase& target, uint64_t presents, uint32_t phases = kTaaPhases);
    void Camera(uint32_t count, const uint8_t* rects);
    void End();
    void DepthCopied(const TargetBase& copy, uint64_t presents);
    // vsc a draw's vertex program constants: tested against a copy it moves with it, or a glow on a wall blinks
    void FollowDepth(const TargetBase* depth, float* vsc) const;
};

// diagnostic: render thread time matching motion draws, their count, matches and passes matched to the frame before
struct MotionStats {
    double ms = 0;
    uint64_t draws = 0;
    uint64_t matched = 0;
    uint64_t kept = 0;
    uint64_t resolves = 0;
    // after each resolve, logs every kMotionLogEvery
    void Resolved();
};

void MultiplyMatrix(const float a[16], const float b[16], float out[16]);
bool InvertMatrix(const float m[16], float out[16]);
float Halton(uint32_t i, uint32_t base);
// a perspective projection the depth can be turned back into view space with
bool Perspective(const float p[16]);
// TaaConstants from the cameras and the depth range; last is now's when there is none
void FillTaaConstants(const MotionCamera& now, const MotionCamera& last, const Viewport& v, TaaConstants& c);

// a draw's identity across frames: its shader, geometry and first texture
uint64_t DrawSignature(const State& s, uint64_t vkey, uint32_t prim, uint32_t start, uint32_t count);

// the motion variants of a draw's shaders
std::string MotionVertexHlsl(std::string s, bool program);
std::string MotionPixelHlsl(std::string s);

// last frame's draws of the camera's pass by signature, with their vertex constants and where the GPU has them
class MotionHistory {
public:
    // where the GPU has a draw's constants: an address, or a buffer and its offset
    struct Upload {
        uint64_t gpu = 0;
        uint64_t offset = 0;
    };
    struct Draw {
        uint32_t at = 0;  // its constants in the frame's bytes
        uint32_t size = 0;
        Upload upload;
        uint32_t next = UINT32_MAX;  // the next draw of its signature
        bool taken = false;
    };
    // a new frame's pass; keep false when the last pass was not the frame before
    void Begin(bool keep);
    // records a draw; last frame's of the same signature with the nearest constants, null for none
    const Draw* Match(uint64_t signature, const uint8_t* now, uint32_t size, Upload upload);
    const uint8_t* Bytes(const Draw& d) const { return frames_[now_ ^ 1].bytes.data() + d.at; }

private:
    struct Chain {
        uint32_t first = 0;
        uint32_t last = 0;
        uint32_t count = 0;
    };
    struct Frame {
        std::vector<Draw> draws;
        std::vector<uint8_t> bytes;
        std::unordered_map<uint64_t, Chain> chains;
    };
    Frame frames_[2];
    int now_ = 0;
};

}  // namespace gpu

namespace d3d {
// on the title's thread: the camera's pass begins, its matrices are set, it ends before the post effects
void SceneBegin();
void SceneCamera(const float* view, const float* proj);
void SceneEnd();
}  // namespace d3d
