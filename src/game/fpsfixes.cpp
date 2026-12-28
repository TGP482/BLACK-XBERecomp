// Everything the game does by a fixed amount a frame, made to run at the speed of its own frame rate at any other
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "game/flash.h"
#include "game/layout.h"
#include "xdk/dsound.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

// Time

constexpr uint32_t kFrameCount = 0x2F4368;
static double g_game_frames;  // since the start, at the game's frame rate
static bool g_game_tick;      // this frame ends one of them

// seconds the last frame took, the frame time the game was made for at most
static float FrameTime() {
    using clock = std::chrono::steady_clock;
    static clock::time_point last;
    static uint32_t frame;
    static float dt = G<float>(kGameFrameTime);
    if (uint32_t f = R32(kFrameCount); f != frame) {
        auto now = clock::now();
        dt = std::min(std::chrono::duration<float>(now - last).count(), G<float>(kGameFrameTime));
        double before = std::floor(g_game_frames);
        g_game_frames += dt / G<float>(kGameFrameTime);
        g_game_tick = std::floor(g_game_frames) != before;
        frame = f;
        last = now;
    }
    return dt;
}

// counts of frames move on and fire hurts only here
bool GameTick(X86Context&, uint8_t*) { return g_game_tick; }

// what a step made once a frame at 30 becomes over the real frame: factor to the power of this
static float FrameShare() { return FrameTime() / G<float>(kGameFrameTime); }

// a blend that takes this share of the way a frame at 30, over the real frame
static float BlendShare(float k) { return 1 - std::pow(1 - k, FrameShare()); }

// The game's timers step one fixed frame time a frame: they step the real one, so any frame rate plays at speed
X86_EXTERN_FUNC(__imp__sub_000BE3F0);
X86_FUNC(sub_000BE3F0) {
    uint32_t t = ctx.ecx;
    auto steps = [t] {
        double parts = double(R32(t + kTimerPartSteps)) / std::max(R32(t + kTimerDivisor), 1u);
        return R32(t + kTimerWholeSteps) + parts;
    };
    double before = steps();
    static std::unordered_map<uint32_t, double> times;  // a float drops part of a short frame after an hour
    double& time = times[t];
    if (float(time) != G<float>(t + kTimerTime)) time = G<float>(t + kTimerTime);  // reset by the game
    __imp__sub_000BE3F0(ctx, base);
    float dt = FrameTime();
    G<float>(t + kTimerDt) = dt / std::max(R32(t + kTimerDivisor), 1u);
    time += (steps() - before) * dt;
    G<float>(t + kTimerTime) = float(time);
}

// frame throttle: sleeps that gave the console's one CPU to the loader
X86_FUNC(sub_001F9130) { Return(ctx, ctx.eax, 1); }

// The Flash menus and HUD tick in whole milliseconds, 33 a frame: the real frame's share, the part of one carried over
static float g_menu_carry;
void MenuTick(X86Context& ctx, uint8_t*) {
    using clock = std::chrono::steady_clock;
    static clock::time_point last;
    float frame = G<float>(kGameFrameTime);
    auto now = clock::now();
    float share = std::min(std::chrono::duration<float>(now - last).count() / frame, 1.0f);
    g_menu_carry += share * std::floor(frame * 1000);
    last = now;
    ctx.eax = uint32_t(g_menu_carry);
    g_menu_carry -= float(ctx.eax);
}

// The Flash player moves its clips 30 times a second. They are drawn on their way from where they were before the
// last step to where it put them, and put back after the draw: the scripts never see it
using ClipLook = std::array<float, 14>;  // the matrix, x and y, then the colours
constexpr int kLookX = 4;
constexpr int kLookAlpha = 6;

struct FlashClip {
    uint32_t character;
    uint32_t depth;
    int parent_frame;
    ClipLook before;
    ClipLook after;
    bool moves;  // from before to after
};
static std::unordered_map<uint32_t, FlashClip> g_flash_clips;
static int g_flash_draws;  // since the last step

static ClipLook& Look(uint32_t clip) { return *static_cast<ClipLook*>(HostPtr(clip + flash::kClipMatrix)); }

static uint32_t Character(uint32_t clip) {
    uint32_t data = R32(clip + flash::kClipData);
    return data && data != flash::kNoData ? R32(data + flash::kDataCharacter) : 0;
}

// the clips on screen, from this one on
template <typename Visit>
static void EachClip(uint32_t clip, int parent_frame, const Visit& visit) {
    for (; clip; clip = R32(clip + flash::kClipNext)) {
        if (!flash::IsClip(clip) || !(R32(clip + flash::kClipFlags) & flash::kClipShown)) continue;
        visit(clip, parent_frame);
        EachClip(flash::FirstChild(clip), flash::Frame(clip), visit);
    }
}

// as the player is about to step a frame
void FlashStep(X86Context&, uint8_t*) {
    g_flash_clips.clear();
    EachClip(flash::FirstMovie(), 0, [](uint32_t clip, int parent_frame) {
        uint32_t depth = R32(clip + flash::kClipDepth);
        g_flash_clips[clip] = {Character(clip), depth, parent_frame, Look(clip), {}, false};
    });
    g_flash_draws = 0;
}

// two of the matrix's numbers are an axis: one that turns keeps its length
static void BlendAxis(const float* from, const float* to, float share, float* axis) {
    float length = std::lerp(std::hypot(from[0], from[1]), std::hypot(to[0], to[1]), share);
    float x = std::lerp(from[0], to[0], share);
    float y = std::lerp(from[1], to[1], share);
    float short_length = std::hypot(x, y);
    float grow = short_length > 0 ? length / short_length : 0;
    axis[0] = x * grow;
    axis[1] = y * grow;
}

static ClipLook BlendLook(const ClipLook& from, const ClipLook& to, float share) {
    ClipLook look = to;
    for (size_t i = kLookAlpha; i < look.size(); i++) look[i] = std::lerp(from[i], to[i], share);
    if (from[kLookAlpha] <= 0) return look;  // it was moved while it was hidden
    BlendAxis(&from[0], &to[0], share, &look[0]);
    BlendAxis(&from[2], &to[2], share, &look[2]);
    for (int i = kLookX; i < kLookAlpha; i++) look[i] = std::lerp(from[i], to[i], share);
    return look;
}

// the same clip, on a timeline that went on by a frame or stands still: a jump to another frame shows at once
static bool Moves(const FlashClip& was, uint32_t clip, int parent_frame) {
    int frames = parent_frame - was.parent_frame;
    return was.character == Character(clip) && was.depth == R32(clip + flash::kClipDepth) &&
           (frames == 0 || frames == 1);
}

// the front end's draw of its Flash movies
X86_EXTERN_FUNC(__imp__sub_00121E60);
X86_FUNC(sub_00121E60) {
    static std::vector<std::pair<uint32_t, ClipLook>> moved;
    moved.clear();
    uint32_t movie = R32(flash::kPlayerReady) == 1 ? flash::FirstMovie() : 0;
    if (movie && !g_flash_clips.empty()) {
        float ms = float(R32(R32(movie + flash::kClipData) + flash::kDataTime)) + g_menu_carry;
        float share = std::min(ms / float(std::max(flash::FrameMs(movie), 1u)), 1.0f);
        EachClip(movie, 0, [share](uint32_t clip, int parent_frame) {
            auto found = g_flash_clips.find(clip);
            if (found == g_flash_clips.end()) return;
            FlashClip& was = found->second;
            ClipLook& look = Look(clip);
            // our own menu rows follow the stock ones a frame late, in time for the second draw
            if (g_flash_draws < 2) {
                was.after = look;
                was.moves = Moves(was, clip, parent_frame) && was.before != was.after;
            }
            // one a script moved since the step stays where it is
            if (!was.moves || look != was.after) return;
            moved.emplace_back(clip, look);
            look = BlendLook(was.before, was.after, share);
        });
    }
    g_flash_draws++;
    __imp__sub_00121E60(ctx, base);
    for (const auto& [clip, look] : moved) Look(clip) = look;
}

// Weapons

// player
constexpr uint32_t kPlayerWeapon = 0x29C;
constexpr uint32_t kPlayerZoom = 0x2A4;
constexpr uint32_t kPlayerFireRequest = 0x32C;

// weapon
constexpr uint32_t kWeaponState = 0xD8;
constexpr uint32_t kWeaponWait = 0xDC;
constexpr uint32_t kWeaponScope = 0x102;  // 2 looks through the scope
constexpr uint32_t kWeaponAiming = 0x105;
// weapon data
constexpr uint32_t kDataScopeZoom = 0xB8;
constexpr uint32_t kDataZoomStep = 0xBC;

// The zoom of the aim grows or shrinks by a fixed share a frame. Whole steps at 30 end past the aim's own zoom:
// it goes on to where they do
void ZoomStep(X86Context& ctx, uint8_t*) {
    bool aiming = G<uint8_t>(ctx.ecx + kWeaponAiming);
    float old = G<float>(R32(ctx.ecx + kWeaponOwner) + kPlayerZoom);
    float now = ctx.xmm[0].f[0];
    float end = now;
    if (aiming) {
        uint32_t data = R32(ctx.ecx + kWeaponData);
        bool scope = G<uint8_t>(ctx.ecx + kWeaponScope) == 2;
        float aim = G<float>(data + (scope ? kDataScopeZoom : kDataAimZoom));
        float step = 1 + G<float>(data + kDataZoomStep);
        end = std::pow(step, std::ceil(std::log(aim) / std::log(step)));
        if (now == old && old >= aim && old < end) now = old * step;
    }
    if (now == old || old <= 0) return;
    bool out = !aiming && old > 1;  // back towards 1
    float zoom = out ? 1 + (old - 1) * std::pow((now - 1) / (old - 1), FrameShare())
                     : old * std::pow(now / old, FrameShare());
    ctx.xmm[0].f[0] = aiming && now > old ? std::min(zoom, end) : zoom;
}

// recoil dies away by a factor a frame
void RecoilDecay(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = std::pow(ctx.xmm[0].f[0], FrameShare()); }

constexpr uint32_t kDataSwayShares = 0x104;

// The gun trails the stick by two shares a frame, read from the weapon's data: scaled for the four blends
static uint32_t g_sway;
static float g_sway_share[2];
void SwayBegin(X86Context& ctx, uint8_t*) {
    g_sway = ctx.eax + kDataSwayShares;
    for (int i = 0; i < 2; i++) {
        float& k = G<float>(g_sway + i * 4);
        g_sway_share[i] = k;
        k = BlendShare(k);
    }
}
void SwayEnd(X86Context&, uint8_t*) {
    if (!g_sway) return;
    for (int i = 0; i < 2; i++) G<float>(g_sway + i * 4) = g_sway_share[i];
    g_sway = 0;
}

// An effect that shows for a count of frames: true when the count moves on. Its first comes at once
static bool EffectTick(float& held, bool first) {
    held = first ? 1 : held + FrameShare();
    if (held < 1 - FrameShare() * 0.05f) return false;  // frame times waver a little
    held -= 1;
    return true;
}

constexpr uint32_t kFlashCount = 0xC9;

// the muzzle flash shows for two frames and lights the gun, ecx its object
X86_EXTERN_FUNC(__imp__sub_0015E6C0);
X86_FUNC(sub_0015E6C0) {
    static float held;
    if (!EffectTick(held, G<uint8_t>(ctx.ecx + kFlashCount) == 0)) return Return(ctx, ctx.eax, 0);
    __imp__sub_0015E6C0(ctx, base);
}

constexpr uint32_t kTracers = 18;
constexpr uint32_t kTracerVertices = 0x100;  // bytes
constexpr uint8_t kTracerStart = 3;

// a tracer goes through a picture a frame. cl its count, esi the tracers left, eax its vertices
bool TracerTick(X86Context& ctx, uint8_t*) {
    static float held[kTracers];
    if (EffectTick(held[(ctx.esi - 1) % kTracers], uint8_t(ctx.ecx) == kTracerStart)) return true;
    ctx.eax += kTracerVertices;
    return false;
}

static float Dt() { return G<float>(R32(kWorld) + kTimerDt); }

// A wait set and tested once a frame lasts whole frames of the game's frame time: as many at any frame rate.
// rest is added, what the last wait ran over by
static float WholeFrames(float wait, float rest) {
    float step = G<float>(kGameFrameTime) / std::max(R32(R32(kWorld) + kTimerDivisor), 1u);
    if (!(Dt() < step)) return wait;
    int frames = 0;
    for (float left = wait; left > 0 && frames < 4096; left -= step) frames++;
    return std::max(frames, 1) * step + rest;
}

static bool g_idle_early;

// the wait between a weapon's shots. The frame of a first shot is part of it: the fire clip runs that frame too
// and holds its next shot where the wait ends
X86_EXTERN_FUNC(__imp__sub_001EEFD0);
X86_FUNC(sub_001EEFD0) {
    uint32_t weapon = R32(ctx.esp + 4);
    float& wait = G<float>(weapon + kWeaponWait);
    float rest = wait;
    float dt = Dt();
    __imp__sub_001EEFD0(ctx, base);
    uint32_t me = R32(weapon + kWeaponOwner);
    if (me == Player()) {
        if (R32(weapon + kWeaponState) != 1 || wait != rest) g_idle_early = false;
        else if (g_idle_early) W32(me + kPlayerFireRequest, 0);  // the fire request is spent, as on the console
    }
    if (wait == rest) return;
    wait = WholeFrames(wait, rest <= 0 && rest > -dt ? rest : -dt);
}

// animation controller
constexpr uint32_t kAnimOwner = 0;
constexpr uint32_t kAnimClip = 0x54;
constexpr uint32_t kAnimName = 0x5C;
constexpr uint32_t kAnimFrom = 0x90;
// animation clip
constexpr uint32_t kAnimClipHash = 0x18;
constexpr uint32_t kAnimClipFades = 0x88;
constexpr uint32_t kFadeSize = 0x28;
constexpr uint32_t kAnimClipFadeSlot = 0x1C8;  // the current fade
constexpr uint32_t kFireLoopHash = 0x6D9D2AC0;

static bool IsFireClip(const std::string& name) {
    static const char* fire[] = {"S_100", "S_110", "S_114", "S_130", "S_170", "S_176"};
    bool fired = false;
    for (auto f : fire) fired |= name.size() >= 5 && name.compare(name.size() - 5, 5, f) == 0;
    return fired;
}

// A fire clip that ends before the wait does hands over to the idle early: the request would start it again.
// An idle fading in over a looping fire clip holds it still instead of running it into its next shot
X86_EXTERN_FUNC(__imp__sub_0017B130);
X86_FUNC(sub_0017B130) {
    uint32_t ac = R32(ctx.esp + 4);
    uint32_t from = R32(ac + kAnimFrom);
    uint32_t clip = R32(ac + kAnimClip);
    if (R32(ac + kAnimOwner) != Player() || !clip) return __imp__sub_0017B130(ctx, base);
    int16_t slot = G<int16_t>(clip + kAnimClipFadeSlot);
    uint32_t fade = clip + kAnimClipFades + slot * kFadeSize;
    __imp__sub_0017B130(ctx, base);
    if (G<int16_t>(clip + kAnimClipFadeSlot) == slot || FrameShare() >= 1) return;
    uint32_t weapon = R32(R32(ac + kAnimOwner) + kPlayerWeapon);
    if (weapon && R32(weapon + kWeaponState) == 1) {
        if (!IsFireClip(ReadCString(ac + kAnimName, 13))) g_idle_early = true;
    }
    // from +0x10 3 and its hash: the looping fire clip
    bool fire = from && R32(from + 0x10) == 3 && R32(from + kAnimClipHash) == kFireLoopHash;
    if (fire && G<uint16_t>(fade + 0x24)) W32(fade + 0x18, 2);
}

// how long a shot holds an enemy's gun sound: past the wait
X86_EXTERN_FUNC(__imp__sub_0013FC20);
X86_FUNC(sub_0013FC20) {
    float& hold = G<float>(ctx.esp + 8);
    hold = WholeFrames(hold, Dt());
    __imp__sub_0013FC20(ctx, base);
}

// Characters

// The player's move speed eases to the stick's by at most a fixed step a frame: the step of a frame at 30
void MoveEase(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] *= FrameShare(); }

// xmm1 the share of the way to its target an enemy's aim takes a frame
void EnemyAimBlend(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] = BlendShare(ctx.xmm[1].f[0]); }

// xmm0 the share of the way to its wanted move an enemy takes a frame
void EnemyMoveBlend(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = BlendShare(ctx.xmm[0].f[0]); }

constexpr uint32_t kAiTurn = 0xA44;

// The enemies take turns to think, one a frame: between the game's frames it is no one's. ebx the AI
X86_EXTERN_FUNC(__imp__sub_001B3420);
X86_FUNC(sub_001B3420) {
    uint32_t at = ctx.ebx + kAiTurn;
    uint32_t turn = R32(at);
    if (!g_game_tick) W32(at, ~0u);
    __imp__sub_001B3420(ctx, base);
    if (!g_game_tick) W32(at, turn);
}

// xmm0 the share of the way the death camera takes a frame
void DeathCameraBlend(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = BlendShare(ctx.xmm[0].f[0]); }

// [esp+8] the share of the way a scripted camera takes a frame
void CameraBlend(X86Context& ctx, uint8_t*) {
    float& k = G<float>(ctx.esp + 8);
    k = BlendShare(k);
}

constexpr uint32_t kShakeClock = 0x70;

// A scripted camera shakes again from 0.6 to 0.63 s, one frame at 30: once, as its clock passes 0.6. xmm0 the new time
bool SecondShake(X86Context& ctx, uint8_t*) {
    float last = std::exchange(G<float>(ctx.edi + kShakeClock), ctx.xmm[0].f[0]);
    return last <= 0.6f && ctx.xmm[0].f[0] > 0.6f;
}

// xmm0 the farthest a character may move a frame
void CharacterTopSpeed(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] *= FrameShare(); }

constexpr uint32_t kControllerPush = 0x118;
constexpr float kPushFade = 0.2f;

// A hit pushes the player, less by a fixed step a frame. esi the controller, xmm0 the push after a full step
void PushFade(X86Context& ctx, uint8_t*) {
    float held_back = kPushFade * (1 - FrameShare());
    float push = ctx.xmm[0].f[0] + held_back;
    G<float>(ctx.esi + kControllerPush) = push;
    ctx.xmm[0].f[0] = push - held_back / 2;  // small steps would add up to a longer push
}

// Physics

// physics [kPhysics]: +0 the solver
constexpr uint32_t kPhysics = 0x2D45F4;
constexpr uint32_t kSolverWorld = 0x18;
// physics world
constexpr uint32_t kPhysicsBodyEnd = 0x270;
constexpr uint32_t kPhysicsBodies = 0x29C;
constexpr uint32_t kPhysicsGravity = 0x360;
constexpr uint32_t kPhysicsGravityStep = 0x370;  // gravity a step squared
constexpr uint32_t kPhysicsStep = 0x380;
constexpr uint32_t kPhysicsRate = 0x384;
constexpr uint32_t kPhysicsRestLimit = 0x390;
// body
constexpr uint32_t kBodyNext = 0x2C;
constexpr uint32_t kBodyImpulse = 0x90;

// bodies stepped by the old step move by the new one
static void ScaleBodies(uint32_t world, float by) {
    static const uint32_t kMove[] = {0x20, 0x24, 0x28, 0x30, 0x34, 0x38, 0xA0, 0xA4, 0xA8};
    uint32_t body = R32(world + kPhysicsBodies);
    for (int left = 4096; body && body != world + kPhysicsBodyEnd && left; left--, body = R32(body + kBodyNext)) {
        for (uint32_t at : kMove) G<float>(body + at) *= by;
        // gravity a step squared, an impulse on top of it a step
        for (int i = 0; i < 12; i += 4) {
            float g = G<float>(world + kPhysicsGravityStep + i);
            float& impulse = G<float>(body + kBodyImpulse + i);
            impulse = (impulse - g) * by + g * by * by;
        }
        G<float>(body + 0x9C) *= by * by;
    }
}

// The physics world steps once a frame by the frame time of the level's start and bodies hold their move a step:
// both follow the real frame time, before the characters write theirs
void PhysicsTime(X86Context&, uint8_t*) {
    uint32_t physics = R32(kPhysics);
    uint32_t solver = physics ? R32(physics) : 0;
    uint32_t world = solver ? R32(solver + kSolverWorld) : 0;
    float dt = FrameTime();
    float share = FrameShare();
    if (!world || !(dt > 0)) return;
    float& step = G<float>(world + kPhysicsStep);
    if (step > 0 && step != dt) ScaleBodies(world, dt / step);
    step = dt;
    G<float>(world + kPhysicsRate) = 1 / dt;
    for (int i = 0; i < 16; i += 4) {
        G<float>(world + kPhysicsGravityStep + i) = G<float>(world + kPhysicsGravity + i) * dt * dt;
    }
    // a body rests once its move a step stays under a limit for a count of steps: the limit shrinks with the
    // step, the count runs at the game's frame rate
    static float limit;
    static float written;
    float& now = G<float>(world + kPhysicsRestLimit);
    if (now != written) limit = now;
    now = written = limit * share * share;
}

// eax the frames until a blast reaches an object, kept in a byte: too many of the real ones wrap around
void BlastDelay(X86Context& ctx, uint8_t*) { ctx.eax = uint32_t(float(ctx.eax) * FrameShare()); }

// a body's damping is a factor a step, its top speed a move a step
void BodyDamping(X86Context& ctx, uint8_t*) {
    for (int i = 0; i < 2; i++)
        if (float& keep = ctx.xmm[i].f[0]; keep > 0) keep = std::pow(keep, FrameShare());
}
void BodyTopSpeed(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] *= FrameShare(); }

// a joint lets its bodies turn apart by at most a set angle a step
void JointTurnCap(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] *= FrameShare(); }
void JointTurnCapNext(X86Context& ctx, uint8_t*) { ctx.xmm[6].f[0] *= FrameShare(); }

// contacts are searched this far ahead at least: twice the fall of a step at the game's frame rate
void ContactReach(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] = 1 / G<float>(kGameFrameTime); }

// a ragdoll brakes for a wall and an enemy heads for its target 8 frames ahead: frames of the game's frame rate
void LookAhead(X86Context& ctx, uint8_t*) {
    if (float share = FrameShare(); share > 0) ctx.xmm[0].f[0] /= share;
}

// A joint's error, its anchors apart or a turn past its limit or lock, is put right within one step and that push
// stays on as speed: put right within a frame of the game's frame rate instead.
// xmm1 the gap of the anchors after the step, xmm2 the part of it the bodies' own motion makes
void JointAnchorGap(X86Context& ctx, uint8_t*) {
    float share = FrameShare();
    for (int i = 0; i < 4; i++) {
        float motion = ctx.xmm[2].f[i];
        ctx.xmm[1].f[i] = motion + (ctx.xmm[1].f[i] - motion) * share;
    }
}

// the turn a step may make on each of three axes, from [esp+0x60] to [esp+0x80]: a lock, or a limit already
// passed, asks for a turn back
constexpr uint32_t kJointTurnLow = 0x60;
constexpr uint32_t kJointTurnHigh = 0x80;
void JointTurnBack(X86Context& ctx, uint8_t*) {
    float share = FrameShare();
    for (uint32_t axis = 0; axis < 12; axis += 4) {
        float& low = G<float>(ctx.esp + kJointTurnLow + axis);
        float& high = G<float>(ctx.esp + kJointTurnHigh + axis);
        bool locked = low == high;
        if (locked || high < 0) high *= share;
        if (locked || low > 0) low *= share;
    }
}

// xmm0 the pull of a thrown object to its target, weighed against 1 of its own way each frame
void ObjectPull(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = std::pow(1 + ctx.xmm[0].f[0], FrameShare()) - 1; }

// flying debris turns by a fixed angle a frame, xmm0, and by a factor less each frame
void DebrisTurn(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] *= FrameShare(); }
void DebrisTurnFade(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = std::pow(ctx.xmm[0].f[0], FrameShare()); }

// Glass

constexpr uint32_t kShardAngle = 0xF4;

// Glass shards (0x1690D0, 0x110 bytes each) move, turn and count down once a frame of the game's frame rate
static bool g_shard_tick;
X86_EXTERN_FUNC(__imp__sub_001690D0);
X86_FUNC(sub_001690D0) {
    static float ticks;
    ticks += FrameShare();
    g_shard_tick = ticks >= 1;
    if (g_shard_tick) ticks -= 1;
    __imp__sub_001690D0(ctx, base);
}
bool ShardTick(X86Context&, uint8_t*) { return g_shard_tick; }

// xmm1 the gain of a shard's turn a frame
void ShardSpinGain(X86Context& ctx, uint8_t*) { ctx.xmm[1].f[0] *= FrameShare(); }

// xmm1 the new turn a frame: the angle takes a share of it
void ShardTurn(X86Context& ctx, uint8_t*) {
    ctx.xmm[0].f[0] = G<float>(ctx.ebx + kShardAngle) + ctx.xmm[1].f[0] * FrameShare();
}

// xmm0 the gain of a shard's move a frame, then the new move
void ShardStep(X86Context& ctx, uint8_t*) {
    float share = FrameShare();
    for (int i = 0; i < 4; i++) ctx.xmm[0].f[i] *= share;
}

// Sound

// A gun's sound state moves on once an update, right before it. Moved between two it can end up in one that has no
// sample to play
static std::vector<uint32_t> g_guns;
X86_EXTERN_FUNC(__imp__sub_0013FC90);
X86_FUNC(sub_0013FC90) {
    if (std::ranges::find(g_guns, ctx.eax) == g_guns.end()) g_guns.push_back(ctx.eax);
    Return(ctx, ctx.eax, 1);
}
static void StepGuns(X86Context& ctx, uint8_t* base, float dt) {
    uint32_t ecx = ctx.ecx;
    for (uint32_t gun : g_guns) {
        ctx.eax = gun;
        ctx.esp -= 8;  // the argument and a return address
        G<float>(ctx.esp + 4) = dt;
        __imp__sub_0013FC90(ctx, base);
    }
    ctx.ecx = ecx;
    g_guns.clear();
}

// The level's sounds count in frames: the shots, impacts and fires let through in one, waits, the steps of a fade. They
// run at the game's frame rate, its clocks show them the time since their last frame
X86_EXTERN_FUNC(__imp__sub_00155960);
X86_FUNC(sub_00155960) {
    static float waited;
    static float world_time;
    static float game_time;
    static uint32_t frames;
    static uint32_t called;
    float step = G<float>(kGameFrameTime);
    float& world_dt = G<float>(R32(kWorld) + kTimerDt);
    float& game_dt = G<float>(R32(kGame) + kGameClockStep);
    uint32_t count = R32(kFrameCount);
    if (count - called > 1) {  // a load: the game's fires wait after a gap in the count
        frames++;
        g_guns.clear();
    }
    called = count;
    dsound::SetRoomPace(step);
    waited += FrameTime();
    world_time += world_dt;
    game_time += game_dt;
    if (waited < step * 0.95f) return Return(ctx, ctx.eax, 0);  // frame times waver a little
    waited = std::max(waited - step, 0.0f);
    StepGuns(ctx, base, step / std::max(R32(R32(kWorld) + kTimerDivisor), 1u));
    float world_was = std::exchange(world_dt, world_time);
    float game_was = std::exchange(game_dt, game_time);
    W32(kFrameCount, ++frames);
    __imp__sub_00155960(ctx, base);
    W32(kFrameCount, count);
    world_dt = world_was;
    game_dt = game_was;
    world_time = game_time = 0;
}

// an engine sound, both are bytes
constexpr uint32_t kSoundPause = 0x2C;  // 1 fades out, 2 is paused, 3 fades back in, 0 plays on
constexpr uint32_t kSoundPauseStep = 0x2D;

// A pause fades a sound by a fifth of its volume a frame. Between the game's frames it stays where the last step left it
static std::unordered_map<uint32_t, float> g_pause_levels;
static bool PauseWaits(uint32_t sound) { return !g_game_tick && G<uint8_t>(sound + kSoundPauseStep); }

// the step of a sound with a voice of its own, esi. Its level goes back in xmm0
X86_EXTERN_FUNC(__imp__sub_000B99E0);
X86_FUNC(sub_000B99E0) {
    uint32_t sound = ctx.esi;
    float& level = g_pause_levels[sound];
    if (PauseWaits(sound)) {
        ctx.xmm[0].f[0] = level;
        return Return(ctx, ctx.eax, 0);
    }
    __imp__sub_000B99E0(ctx, base);
    level = G<uint8_t>(sound + kSoundPause) ? ctx.xmm[0].f[0] : 1;
}

// the step of a sound that shares its voice with others, ecx. Its level goes back on the FPU stack
X86_EXTERN_FUNC(__imp__sub_000B7A70);
X86_FUNC(sub_000B7A70) {
    float& level = g_pause_levels[ctx.ecx];
    if (PauseWaits(ctx.ecx)) {
        x87_push(ctx, level);
        return Return(ctx, ctx.eax, 0);
    }
    __imp__sub_000B7A70(ctx, base);
    level = float(X87_ST(0));
}

// Materials

constexpr uint32_t kMaterialSpeed = 0x20;
constexpr float kPhaseStep = 0.01f;

// Animated materials count frames for their phase, 0 to 1. ebp+8 the material, eax where the phase sits
void MaterialPhase(X86Context& ctx, uint8_t*) {
    int speed = G<int8_t>(R32(ctx.ebp + 8) + kMaterialSpeed);
    G<float>(ctx.eax) = float(std::fmod(speed * g_game_frames * kPhaseStep, 1.0));
}
// xmm0 a phase that just took a full step
void MaterialPhaseStep(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] -= kPhaseStep * (1 - FrameShare()); }

// HUD

// xmm0 what the text of a pickup count grows or shrinks by a frame
void CountPulse(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = std::pow(ctx.xmm[0].f[0], FrameShare()); }

// a shot throws a round off the magazine: xmm3 its turn a frame, edi its move, xmm0 and xmm1 the place after it
void HudRoundTurn(X86Context& ctx, uint8_t*) { ctx.xmm[3].f[0] *= FrameShare(); }
void HudRoundMove(X86Context& ctx, uint8_t*) {
    float held_back = 1 - FrameShare();
    ctx.xmm[0].f[0] -= G<float>(ctx.edi - 4) * held_back;
    ctx.xmm[1].f[0] += G<float>(ctx.edi) * held_back;
}

// a big magazine throws a round once its shots add up to 0.04 s, a frame each: xmm0 a frame of the game's frame rate
void HudRoundWait(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = G<float>(kGameFrameTime); }

// The mission stats wait 0.01 s between steps, less than a frame at 30: they wait one of the game's frames instead.
// ebx the wait, what it ran over by is kept
void StatWait(X86Context& ctx, uint8_t*) { ctx.xmm[0].f[0] = G<float>(ctx.ebx) + G<float>(kGameFrameTime); }

// Blur and films

// the blur holds for the animation's frames times the last frame's time: frames of the game's frame rate instead
constexpr uint32_t kAnimationFrames = 0x1C;
void ReloadBlurHold(X86Context& ctx, uint8_t*) {
    float frames = G<float>(ctx.ecx + kAnimationFrames);
    ctx.xmm[0].f[0] = frames * G<float>(kGameFrameTime);
}

// movie
constexpr uint32_t kMovieFrameLength = 0x54;
constexpr uint32_t kMovieClockStep = 0x5C;

// a film keeps the frame time of its start: its frame length, and its clock's step
void FilmTime(X86Context&, uint8_t*) {
    uint32_t game_object = R32(kGame);
    uint32_t player = game_object + kFrontEnd + kFilmPlayer;
    uint32_t state = R32(player + kFilmState);
    uint32_t movie = R32(player);
    if (!movie || state < 4 || state > kFilmPlaying) return;
    G<float>(movie + kMovieFrameLength) = G<float>(kGameFrameTime);
    G<float>(movie + kMovieClockStep) = G<float>(game_object + kGameClockStep);
}
