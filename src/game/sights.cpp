// Aiming brings the gun up to the eye with its sights in line and slows the player down. The zoom, the spread and
// where bullets start stay the game's
#include <algorithm>
#include <iterator>

#include "common/options.h"
#include "game/gun.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

// player
constexpr uint32_t kPlayerView = 0xD0;  // left, up, forward, the eye
constexpr uint32_t kPlayerWeapon = 0x29C;
constexpr uint32_t kPlayerController = 0x324;
constexpr uint32_t kPlayerAnimation = 0x328;
constexpr uint32_t kPlayerGunMatrix = 0x420;  // in the view: x left, y up, z forward
constexpr uint32_t kPlayerWallPush = 0x4A0;   // how far a wall pushes the gun back
constexpr uint32_t kControllerCrouch = 0x40;
constexpr uint32_t kControllerAim = 0x45;
// animation: the joints' matrices as the gun is drawn, 64 bytes each
constexpr uint32_t kAnimationPose = 0x54;
constexpr uint32_t kPoseJoints = 0x50;
// weapon: +0 its id
constexpr uint32_t kWeaponState = 0xD8;
constexpr uint32_t kLastShotState = 3;  // 0 idle, 1 to 3 a shot, past them the hands are busy
constexpr uint32_t kWeaponAiming = 0x105;

constexpr float kRaiseTime = 0.25f;
constexpr float kSettleTime = 0.2f;  // for the kick of the last shot to die away
constexpr float kShotPush = 0.15f;   // of a shot's animation, the rest would cover the view
constexpr float kCrouchDrift = 0.75f;

// How a kind of gun handles while aimed. A turn counts in degrees a 60th of a second
struct Handling {
    float speed;  // times walking and running
    float drift;  // degrees the gun wanders on its own
    float drift_pace;
    float turn_limit;
    float pitch;  // degrees the gun turns for a turn of one
    float yaw;
    float side;  // metres it moves
    float lift;
    float shot_turn;  // of a shot's animation
};
constexpr Handling kRifle = {0.4f, 0.02f, 0.8f, 2, 0.1f, 0.1f, 0.0013f, 0.0064f, 0.15f};
constexpr Handling kLooseRifle = {0.4f, 0.28f, 0.8f, 2, 0.1f, 0.1f, 0.0013f, 0.0064f, 0.15f};
constexpr Handling kSmg = {0.8f, 0.02f, 0.9f, 4, 0.1f, 0, 0.002f, 0.0025f, 0.15f};
constexpr Handling kPistol = {0.8f, 0.28f, 1, 6, 0, 0, 0.0041f, 0.0064f, 0.15f};
constexpr Handling kRevolver = {0.8f, 0.28f, 1, 6, 0, 0, 0.0041f, 0.0064f, 0.4f};
constexpr Handling kShotgun = {0.4f, 0.02f, 0.8f, 8, 0.1f, 0.1f, 0.001f, 0.003f, 0.15f};
constexpr Handling kPumpShotgun = {0.8f, 0.02f, 0.8f, 8, 0.1f, 0.1f, 0.001f, 0.003f, 0.15f};
constexpr float kTurnEase = 6.0f;  // a second

// A gun's sights on its model, in metres
struct Sights {
    const Handling* handling;  // none leaves the game's own aim
    uint32_t joint;            // the gun's in its skeleton
    float rear[2];             // up and along the barrel
    float front[2];
    float distance;  // of the rear sight from the eye, 0 for a gun that is not raised
};

// by weapon id
constexpr Sights kSights[] = {
    {&kPistol, 20, {0.0690f, 0.065f}, {0.0679f, -0.120f}, 0.26f},       // DC3 Elite
    {&kShotgun, 20, {0.0965f, 0.190f}, {0.0888f, 0.550f}, 0.24f},       // Spaz
    {&kRifle},                                                          // Walther 2000, has a scope
    {&kSmg, 20, {0.0785f, -0.138f}, {0.0764f, 0.150f}, 0.22f},          // Uzi
    {&kRifle, 20, {0.1254f, -0.058f}, {0.1206f, 0.252f}, 0.28f},        // G36C
    {&kLooseRifle, 20, {0.1024f, 0.162f}, {0.1028f, 0.553f}, 0.21f},    // AK47
    {},                                                                 // RPG, the game raises it and slows down
    {&kRifle, 20, {0.1010f, 0.056f}, {0.1010f, 0.420f}, 0.24f},         // M203
    {&kSmg, 20, {0.1125f, -0.012f}, {0.1133f, 0.082f}, 0.22f},          // Mac 10
    {&kSmg, 20, {0.1300f, -0.090f}, {0.1285f, 0.054f}, 0.30f},          // P90
    {&kRifle, 17, {0.1310f, -0.063f}, {0.1316f, 0.481f}, 0.21f},        // M249
    {&kRevolver, 28, {0.0776f, -0.016f}, {0.0778f, 0.184f}, 0.26f},     // Magnum
    {&kRifle, 18, {0.1540f, -0.041f}, {0.1460f, 0.385f}, 0.28f},        // M16A2
    {&kPumpShotgun, 20, {0.0850f, 0.228f}, {0.0887f, 0.696f}, 0.24f},   // Remington
    {&kPistol, 20, {0.0630f, 0.080f}, {0.0622f, -0.090f}, 0.26f},       // Glock
    {&kSmg, 20, {0.1216f, -0.066f}, {0.1168f, 0.266f}, 0.21f},          // MP5
    {&kRifle, 18, {0.1540f, -0.041f}, {0.1460f, 0.385f}, 0.28f},        // M16A2 with the M203
};

// The rear sight from the eye at the hip, left, up, forward, and the turns that put the front one straight ahead of it
struct Line {
    float rear[3];
    float yaw;
    float pitch;
    float roll;
};

// by weapon id, as the idle animation starts: every shot's animation starts there too
constexpr Line kRest[] = {
    {{-0.0827f, -0.0603f, 0.2334f}, -0.23f, 0.72f, -0.75f},   // DC3 Elite
    {{-0.0797f, -0.0283f, 0.3001f}, -1.48f, -0.76f, 2.04f},   // Spaz
    {},                                                       // Walther 2000
    {{-0.1105f, -0.0361f, 0.2214f}, 1.21f, 1.20f, -0.25f},    // Uzi
    {{-0.0826f, -0.0272f, 0.0624f}, -0.38f, 1.30f, -0.88f},   // G36C
    {{-0.0813f, -0.0327f, 0.2663f}, 3.54f, 0.34f, -1.25f},    // AK47
    {},                                                       // RPG
    {{-0.1370f, -0.0512f, 0.3450f}, -3.97f, 3.92f, -0.71f},   // M203
    {{-0.1315f, -0.0114f, 0.3645f}, -2.20f, 3.85f, 0.15f},    // Mac 10
    {{-0.1010f, 0.0150f, 0.3316f}, -4.01f, 3.42f, -0.85f},    // P90
    {{-0.0903f, -0.0141f, 0.1082f}, -3.46f, 2.04f, -0.90f},   // M249
    {{-0.1026f, -0.0395f, 0.3245f}, -5.12f, 3.13f, 0.14f},    // Magnum
    {{-0.0705f, -0.0095f, 0.1435f}, 0.38f, -0.56f, -1.16f},   // M16A2
    {{-0.0668f, -0.0435f, 0.2044f}, -2.01f, 2.53f, 1.38f},    // Remington
    {{-0.0827f, -0.0665f, 0.2186f}, -0.23f, 0.79f, -0.75f},   // Glock
    {{-0.0666f, -0.0257f, 0.1330f}, -2.52f, 3.13f, -0.84f},   // MP5
    {{-0.1106f, -0.0132f, 0.2095f}, 0.39f, 2.62f, -1.21f},    // M16A2 with the M203
};
static_assert(std::size(kRest) == std::size(kSights));

static Sights g_sights;
static float g_time;    // 0 at the hip, 1 aimed
static float g_aimed;   // the same, eased
static float g_raised;  // g_aimed for a gun that comes up
static float g_hip[16];

static Line g_line;
static float g_settled = 1;  // 0 at a shot, 1 once its kick is over

// the gun's own movement once aimed, about the eye
static float g_drift_time;
static float g_forward[3];  // the last frame's view
static float g_turn[4];     // eased: pitch, yaw, side, lift
static float g_sway[3];     // pitch, yaw, roll

static float Ease(float t) { return t * t * (3 - 2 * t); }

static float Degrees(float y, float x) { return std::atan2(y, x) * 57.29578f; }

// a gun without an aim zoom never aims for the game, the button alone raises it
static bool Aiming(uint32_t player) {
    uint32_t weapon = R32(player + kPlayerWeapon);
    if (G<float>(R32(weapon + kWeaponData) + kDataAimZoom) > 1) return G<uint8_t>(weapon + kWeaponAiming);
    return G<uint8_t>(R32(player + kPlayerController) + kControllerAim) && R32(weapon + kWeaponState) <= kLastShotState;
}

static void UpdateRaise(uint32_t player, float dt) {
    uint32_t id = G<uint8_t>(R32(player + kPlayerWeapon));
    bool on = game::Opt().aim_down_sights && id < std::size(kSights);
    g_sights = on ? kSights[id] : Sights{};
    float step = Aiming(player) ? dt / kRaiseTime : -dt / kRaiseTime;
    g_time = g_sights.handling ? std::clamp(g_time + step, 0.0f, 1.0f) : 0.0f;
    g_aimed = Ease(g_time);
    g_raised = g_sights.distance > 0 ? g_aimed : 0.0f;
}

static float Mix(float from, float to, float share) { return from + (to - from) * share; }

// Where the sights are this frame. Following the joint cancels the game's animation, all but a little of a shot's
static void FindSights(uint32_t player, float dt) {
    uint32_t weapon = R32(player + kPlayerWeapon);
    uint32_t pose = R32(R32(player + kPlayerAnimation) + kAnimationPose);
    uint32_t joints = pose ? R32(pose + kPoseJoints) : 0;
    if (!joints) return;
    const float* joint = &G<float>(joints + g_sights.joint * 64);
    const float* up = joint + 4;
    const float* along = joint + 8;
    Line now;
    float ahead[3];
    float top[3] = {up[0], up[1], up[2]};
    for (int i = 0; i < 3; i++) {
        now.rear[i] = joint[12 + i] + up[i] * g_sights.rear[0] + along[i] * g_sights.rear[1];
        ahead[i] = up[i] * (g_sights.front[0] - g_sights.rear[0]) + along[i] * (g_sights.front[1] - g_sights.rear[1]);
    }
    now.yaw = -Degrees(ahead[0], ahead[2]);
    Turn(ahead[2], ahead[0], now.yaw);
    Turn(top[2], top[0], now.yaw);
    now.pitch = Degrees(ahead[1], ahead[2]);
    Turn(top[1], top[2], now.pitch);
    now.roll = Degrees(top[0], top[1]);

    uint32_t state = R32(weapon + kWeaponState);
    bool shooting = state >= 1 && state <= kLastShotState;
    g_settled = shooting ? 0.0f : std::min(g_settled + dt / kSettleTime, 1.0f);
    float still = Mix(1 - kShotPush, 1, Ease(g_settled));
    float level = Mix(1 - g_sights.handling->shot_turn, 1, Ease(g_settled));
    const Line& rest = kRest[G<uint8_t>(weapon)];
    for (int i = 0; i < 3; i++) g_line.rear[i] = Mix(rest.rear[i], now.rear[i], still);
    g_line.yaw = Mix(rest.yaw, now.yaw, level);
    g_line.pitch = Mix(rest.pitch, now.pitch, level);
    g_line.roll = Mix(rest.roll, now.roll, level);
}

// The gun wanders a little and shifts with the player's turns
static void UpdateSway(uint32_t player, float dt) {
    const Handling& h = *g_sights.handling;
    const float* view = &G<float>(player + kPlayerView);
    float was[3] = {};  // last frame's forward in this frame's view
    for (int i = 0; i < 9; i++) was[i / 3] += g_forward[i % 3] * view[i / 3 * 4 + i % 3];
    std::copy(view + 8, view + 11, g_forward);
    if (dt <= 0) return;
    float limit = h.turn_limit;
    float down = std::clamp(Degrees(was[1], was[2]) / (dt * 60), -limit, limit);
    float left = std::clamp(-Degrees(was[0], was[2]) / (dt * 60), -limit, limit);
    const float target[4] = {down * h.pitch, left * h.yaw, left * h.side, down * h.lift};
    float share = 1 - std::exp(-kTurnEase * dt);
    for (int i = 0; i < 4; i++) g_turn[i] += (target[i] - g_turn[i]) * share;
    g_drift_time += dt * h.drift_pace;
    bool crouched = G<uint8_t>(R32(player + kPlayerController) + kControllerCrouch);
    float drift = h.drift * (crouched ? kCrouchDrift : 1.0f);
    g_sway[0] = g_turn[0] + std::sin(g_drift_time) * drift;
    g_sway[1] = g_turn[1] + std::sin(g_drift_time * 0.7f) * drift;
    g_sway[2] = std::sin(g_drift_time * 0.5f) * drift;
}

// v in the view
static void Raise(float* v, bool point) {
    for (int i = 0; point && i < 3; i++) v[i] -= g_line.rear[i];
    Turn(v[2], v[0], g_line.yaw * g_raised);
    Turn(v[1], v[2], g_line.pitch * g_raised);
    Turn(v[0], v[1], g_line.roll * g_raised);
    for (int i = 0; point && i < 3; i++) v[i] += g_line.rear[i] * (1 - g_raised);
    if (point) {
        v[0] += g_turn[2] * g_raised;
        v[1] += g_turn[3] * g_raised;
        v[2] += g_sights.distance * g_raised;
    }
    Turn(v[1], v[2], g_sway[0] * g_raised);
    Turn(v[2], v[0], g_sway[1] * g_raised);
    Turn(v[0], v[1], g_sway[2] * g_raised);
}

float sights::Raised() { return g_raised; }

void sights::RaisePoint(float* point) {
    const float* view = &G<float>(Player() + kPlayerView);
    const float* eye = view + 12;
    float v[3] = {};
    for (int i = 0; i < 9; i++) v[i / 3] += (point[i % 3] - eye[i % 3]) * view[i / 3 * 4 + i % 3];
    Raise(v, true);
    for (int i = 0; i < 3; i++) point[i] = eye[i] + v[0] * view[i] + v[1] * view[4 + i] + v[2] * view[8 + i];
}

void sights::RaiseMatrix(float* m) {
    for (int row = 0; row < 4; row++) Raise(m + row * 4, row == 3);
}

void sights::SwapGun() { std::swap_ranges(g_hip, g_hip + 16, &G<float>(Player() + kPlayerGunMatrix)); }

// ebx the player, the gun's matrix just made
void RaiseGun(X86Context& ctx, uint8_t*) {
    float dt = G<float>(R32(kWorld) + kTimerDt);
    UpdateRaise(ctx.ebx, dt);
    float* gun = &G<float>(ctx.ebx + kPlayerGunMatrix);
    std::copy(gun, gun + 16, g_hip);
    if (g_sights.distance <= 0) return;
    FindSights(ctx.ebx, dt);
    UpdateSway(ctx.ebx, dt);
    if (g_raised <= 0) return;
    const float* push = &G<float>(ctx.ebx + kPlayerWallPush);
    for (int row = 0; row < 4; row++) {
        float* v = gun + row * 4;
        // the game's sway at the hip goes
        for (int i = 0; i < 3; i++) v[i] = Mix(v[i], row == 3 ? -push[i] : float(row == i), g_raised);
        Raise(v, row == 3);
    }
}

// The player's move: xmm0 top speed, esp+0xC the speed sideways, then ahead and back
void AimSpeed(X86Context& ctx, uint8_t*) {
    float slow = Mix(lean::Speed(), g_aimed > 0 ? g_sights.handling->speed : 1.0f, g_aimed);
    ctx.xmm[0].f[0] *= slow;
    for (uint32_t at = 0xC; at <= 0x14; at += 4) G<float>(ctx.esp + at) *= slow;
}

// esp+0x9C the crosshair's alpha: it goes as the sights come up
void FadeCrosshair(X86Context& ctx, uint8_t*) { G<float>(ctx.esp + 0x9C) *= 1 - g_raised; }
