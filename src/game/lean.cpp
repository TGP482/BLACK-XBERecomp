// Leaning out to a side: the eye moves over, the gun and its shots with it. Walls hold it back
#include <algorithm>
#include <cmath>

#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "game/gun.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

// player
constexpr uint32_t kPlayerView = 0xD0;        // left, up, forward, the eye
constexpr uint32_t kPlayerGunMatrix = 0x420;  // in the view: x left, y up, z forward

// eax a line's start, ecx its end: true in al on a hit, its share of the line at hit+0x20
constexpr uint32_t kTraceLine = 0x1DAFF0;
constexpr uint32_t kTraceWalls = 0x13;  // what the gun is pushed back by
constexpr uint32_t kHitShare = 0x20;
constexpr uint32_t kHitSize = 0x40;

constexpr float kMost = 0.5f;
constexpr float kOutTime = 0.35f;
constexpr float kBackTime = 0.28f;
constexpr float kReach = 0.508f;  // metres the eye moves at a share of 1
constexpr float kDip = 16.0f;     // degrees below level it moves at
constexpr float kRoom = 0.2f;     // metres kept to a wall
constexpr float kSpeed = 0.4f;    // times walking and running
constexpr float kGunRoll = 2.0f;  // degrees, against the lean
constexpr float kGunShift = 0.04f;

static float g_lean;  // left -kMost to right kMost
static int g_asked;   // the keys this frame, none in scripted scenes

// fast at first and slow at the end, 1 at a lean of 1
static float Share(float lean) { return lean * (2 - std::fabs(lean)); }

float lean::Speed() { return 1 - (1 - kSpeed) * std::fabs(g_lean) / kMost; }

bool lean::Leaning() { return g_lean != 0; }

// The player's input, not run in scripted scenes
void LeanInput(X86Context&, uint8_t*) { g_asked = game::Opt().lean ? input::Lean() : 0; }

// the way the eye goes at a share, left the view's own
static void Path(const float* left, float share, float* way) {
    float dip = kDip * share * 3.14159265f / 180.0f;
    for (int i = 0; i < 3; i++) way[i] = -left[i] * kReach * share * std::cos(dip);
    way[1] -= kReach * share * std::sin(dip);
}

// how far the player can lean to a side before a wall
static float RoomToLean(X86Context& ctx, float side) {
    static const uint32_t start = mem::AllocSystem(32 + kHitSize, 16);
    const uint32_t end = start + 16;
    const uint32_t hit = start + 32;
    const float* view = &G<float>(ctx.esi + kPlayerView);
    float way[3];
    Path(view, side, way);
    for (int i = 0; i < 3; i++) {
        G<float>(start + i * 4) = view[12 + i];
        G<float>(end + i * 4) = view[12 + i] + way[i] * (1 + kRoom / kReach);
    }
    G<float>(start + 12) = G<float>(end + 12) = 0;
    X86Context call = ctx;
    call.eax = start;
    call.ecx = end;
    bool wall = CallGuest(call, kTraceLine, {R32(kWorld), kTraceWalls, ctx.esi, 1, hit}) & 0xFF;
    if (!wall) return kMost;
    float share = G<float>(hit + kHitShare) * (1 + kRoom / kReach) - kRoom / kReach;
    return std::min(1 - std::sqrt(1 - std::clamp(share, 0.0f, 1.0f)), kMost);
}

// esi a character, its view just made
void LeanView(X86Context& ctx, uint8_t*) {
    if (ctx.esi != Player()) return;
    float dt = G<float>(R32(kWorld) + kTimerDt);
    float back = std::min(std::fabs(g_lean), dt * kMost / kBackTime);
    if (g_asked) g_lean = std::clamp(g_lean + g_asked * dt * kMost / kOutTime, -kMost, kMost);
    else g_lean -= std::copysign(back, g_lean);
    g_asked = 0;
    if (g_lean == 0) return;
    float room = RoomToLean(ctx, std::copysign(1.0f, g_lean));
    g_lean = std::clamp(g_lean, -room, room);
    float* view = &G<float>(ctx.esi + kPlayerView);
    float way[3];
    Path(view, Share(g_lean), way);
    for (int i = 0; i < 3; i++) view[12 + i] += way[i];
}

// ebx the player, the gun's matrix just made
void LeanGun(X86Context& ctx, uint8_t*) {
    float share = Share(g_lean);
    float* gun = &G<float>(ctx.ebx + kPlayerGunMatrix);
    for (int row = 0; share != 0 && row < 4; row++) Turn(gun[row * 4], gun[row * 4 + 1], -kGunRoll * share);
    gun[12] -= kGunShift * share * (1 - sights::Raised());
}
