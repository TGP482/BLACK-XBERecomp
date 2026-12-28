// Sprint: a burst of speed that runs out and comes back with rest, the gun held low and across the view
#include <algorithm>
#include <cmath>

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
constexpr uint32_t kPlayerState = 0x384;
constexpr uint32_t kNoView = 2;  // in this state the game leaves the view as it was
constexpr uint32_t kPlayerGunMatrix = 0x420;  // in the view: x left, y up, z forward
// weapon
constexpr uint32_t kWeaponState = 0xD8;  // 0 when nothing is going on
constexpr uint32_t kWeaponEntry = 0xE8;  // in the weapon table
constexpr uint32_t kEntryType = 0x1C;
constexpr uint32_t kPistol = 1;
constexpr uint32_t kMagnum = 18;

constexpr float kLongest = 7.0f;   // seconds from fully rested
constexpr float kShortest = 1.0f;  // rested this long before the next one, a second of rest buys a second
constexpr float kSpeed = 1.5f;     // times running
constexpr float kSideways = 0.667f;
constexpr float kForward = 105.0f / 127.0f;  // the stick has to be pushed this far ahead

constexpr float kLowerTime = 0.3f;
constexpr float kRaiseTime = 0.25f;
constexpr float kStride = 0.7f;  // seconds for a step with each foot
constexpr float kEyeSide = 0.17f;  // metres the eye moves each way
constexpr float kEyeLift = 0.08f;

// How a gun is carried, in degrees and metres. The swing goes side to side with the steps, positive to the right
struct Carry {
    float yaw;  // to the left
    float yaw_swing;
    float pitch;  // down
    float pitch_swing;
    float move[3];  // left, up, forward
    float swing;
    float bounce;
};
constexpr Carry kLongGun = {50, 0, 28, -4, {-0.02f, -0.06f, 0.05f}, 0.07f, 0.02f};  // across the body
constexpr Carry kHandgun = {15, 8, 0, 0, {0, -0.11f, 0}, 0.05f, 0.02f};  // low and still pointing ahead

static bool g_sprinting;
static bool g_asked;     // SprintInput ran this frame, it does not in scripted scenes
static bool g_released;  // the button came up since the last start
static float g_left = kLongest;
static float g_lowered;  // 0 the gun is up, 1 all the way down
static float g_stride;   // 0 to 1

// The player's move, esi the controller. xmm0 top speed, esp+0xC and esp+0x10 the speeds sideways and ahead,
// ebp+8 the stick ahead
void SprintInput(X86Context& ctx, uint8_t*) {
    uint32_t c = ctx.esi;
    uint32_t weapon = R32(R32(c + kControllerPlayer) + kPlayerWeapon);
    bool busy = G<uint8_t>(c + kControllerCrouch) || G<uint8_t>(c + kControllerFire) ||
                G<uint8_t>(c + kControllerAim) || !weapon || R32(weapon + kWeaponState);
    bool able = !busy && G<float>(ctx.ebp + 8) >= kForward;
    bool held = G<float>(R32(R32(c + kControllerPad) + kPadInputs) + kInputBlack) > 0.1f;
    if (!held) g_released = true;
    if (g_sprinting) {
        g_sprinting = able && g_left > 0;
    } else if (able && held && g_released && g_left >= kShortest) {
        g_sprinting = true;
        g_released = false;
    }
    g_asked = true;
    // no shot until the gun is back up
    if (g_lowered > 0) G<uint8_t>(c + kControllerFire) = 0;
    if (!g_sprinting) return;
    float speed = ctx.xmm[0].f[0] * kSpeed;
    ctx.xmm[0].f[0] = speed;
    G<float>(ctx.esp + 0x10) = speed;
    G<float>(ctx.esp + 0xC) = speed * kSideways;
}

static void Turn(float& a, float& b, float degrees) {
    float angle = degrees * 3.14159265f / 180.0f;
    float s = std::sin(angle);
    float c = std::cos(angle);
    float old = a;
    a = old * c - b * s;
    b = old * s + b * c;
}

static void UpdateSprint(float dt) {
    g_sprinting = g_sprinting && g_asked;
    g_asked = false;
    g_left = std::clamp(g_left + (g_sprinting ? -dt : dt), 0.0f, kLongest);
    float step = g_sprinting ? dt / kLowerTime : -dt / kRaiseTime;
    g_lowered = std::clamp(g_lowered + step, 0.0f, 1.0f);
    g_stride = g_lowered > 0 ? std::fmod(g_stride + dt / kStride, 1.0f) : 0.0f;
}

// The eye moves with the steps and the gun with it. The view is made anew each frame, so nothing adds up
static void ShakeView(uint32_t player, float low, float swing) {
    if (R32(player + kPlayerState) == kNoView) return;
    const float* left = &G<float>(player + kPlayerView);
    float* eye = &G<float>(player + kPlayerView + 48);
    float lift = std::cos(g_stride * 12.566371f + 1.87f);  // it drops a little after the gun does
    for (int i = 0; i < 3; i++) eye[i] -= left[i] * kEyeSide * swing * low;
    eye[1] += kEyeLift * lift * low;
}

// ebx the player, the gun's matrix just made
void SprintGun(X86Context& ctx, uint8_t*) {
    UpdateSprint(G<float>(R32(kWorld) + kTimerDt));
    if (g_lowered <= 0) return;
    float low = g_lowered * g_lowered * (3 - 2 * g_lowered);
    float swing = std::cos(g_stride * 6.2831853f);
    float bounce = std::cos(g_stride * 12.566371f);  // twice a stride, lowest at both ends of the swing
    ShakeView(ctx.ebx, low, swing);
    uint32_t type = R32(R32(R32(ctx.ebx + kPlayerWeapon) + kWeaponEntry) + kEntryType);
    const Carry& carry = type == kPistol || type == kMagnum ? kHandgun : kLongGun;
    float pitch = (carry.pitch + carry.pitch_swing * swing) * low;
    float yaw = (carry.yaw + carry.yaw_swing * swing) * low;
    const float grip[3] = {-0.1f, -0.15f, 0.35f};  // turns about this point, metres from the eye
    const float move[3] = {carry.move[0] - carry.swing * swing, carry.move[1] - carry.bounce * bounce, carry.move[2]};
    for (uint32_t row = 0; row < 4; row++) {
        float* v = &G<float>(ctx.ebx + kPlayerGunMatrix + row * 16);
        bool position = row == 3;
        for (int i = 0; position && i < 3; i++) v[i] -= grip[i];
        Turn(v[1], v[2], pitch);
        Turn(v[2], v[0], yaw);
        for (int i = 0; position && i < 3; i++) v[i] += grip[i] + move[i] * low;
    }
}
