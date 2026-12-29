// AMD FSR 3.1 upscaling, built from the open source AMD FSR SDK; its shaders sit in the FSR folder beside the exe
#pragma once
#include <cstdint>

#include "d3d/motion.h"

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
struct VkDevice_T;
struct VkPhysicalDevice_T;
struct VkCommandBuffer_T;
struct VkImage_T;

namespace fsr {

// before the device: whether the FSR folder holds the shaders
void Load();
// the device made: what this GPU supports
void SetDevice(ID3D12Device* dev);
// Vulkan's, with its vkGetDeviceProcAddr; FSR's shaders are then built as SPIR-V
void SetDevice(VkDevice_T* dev, VkPhysicalDevice_T* gpu, void* get_device_proc);
bool OnVulkan();
// before the device goes
void Shutdown();

bool Upscaling();

// why FSR does not run: its shaders are not in the FSR folder, or this GPU lacks it
enum class Status { Ready, MissingFiles, NotSupported };
Status UpscalingStatus();
// the menu's note after a value, empty when ready
const char* StatusNote(Status s);

// render resolutions with ANTI ALIASING on FSR: the percentages FSR names a mode for
struct ModePoint {
    uint32_t percent;
    const char* name;
    float fraction;  // the mode's own render size over the output's
};
inline constexpr ModePoint kModes[] = {
    {33, "ULTRA PERFORMANCE", 1.0f / 3}, {50, "PERFORMANCE", 0.5f}, {59, "BALANCED", 1.0f / 1.7f},
    {67, "QUALITY", 1.0f / 1.5f},        {100, "NATIVE AA", 1.0f},
};

// the scene's share of the output at a render resolution: a mode's own, else the percentage
inline float SceneFraction(uint32_t percent) {
    for (const ModePoint& m : kModes) {
        if (m.percent == percent) return m.fraction;
    }
    return float(percent) / 100.0f;
}
constexpr uint32_t kMinPercent = 33;
constexpr uint32_t kMaxPercent = 100;

// a resource as FSR reads or writes it: Direct3D's res with the typed DXGI_FORMAT of a typeless one, 0 for its own;
// on Vulkan image with its VkFormat
struct Image {
    ID3D12Resource* res = nullptr;
    uint32_t format = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    VkImage_T* image = nullptr;
};

// one upscale: the scene drawn at the render resolution into output's size
struct Frame {
    Image color;
    Image depth;   // the scene's
    Image motion;  // last frame's uv minus this frame's, jitter left out
    Image output;
    gpu::MotionCamera camera;
    float jitter[2] = {};  // pixels, as the projection was offset
    bool reset = false;    // nothing carries over from the last frame
};

// on the render thread's list, inputs readable by shaders and output in unordered access; false when not run.
// Vulkan: inputs in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, output in VK_IMAGE_LAYOUT_GENERAL
bool Upscale(ID3D12GraphicsCommandList* cl, const Frame& f);
bool Upscale(VkCommandBuffer_T* cmd, const Frame& f);

}  // namespace fsr
