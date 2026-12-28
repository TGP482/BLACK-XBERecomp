// LOAD CHECKPOINT on the pause menu, under the restart button once the mission has a checkpoint. It asks on the page
// restart asks on, then the mission starts again from the checkpoint as it does after a death.
#include <cstring>
#include <iterator>

#include "common/translations.h"
#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
using flash::Member;

namespace {

// string ids
constexpr uint32_t kButtonText = 0xB848128A;      // RC_CHECKPOINT, our own
constexpr uint32_t kRestartTitle = 0xA51DED91;    // FE_RESTART
constexpr uint32_t kRestartWarning = 0x1C86549F;  // FE_RESTARTWARNING

constexpr char kPage[] = "PauseMenu";
constexpr char kButtonName[] = "LoadCheckpoint";
constexpr int kButtonDepth = 100;
constexpr float kPitch = 25.0f;  // between the stock buttons
constexpr const char* kBelow[] = {"Options", "Quit", "SelectPrompt", "ConfirmPrompt", "BackPrompt"};

// where a clip was put, to tell when the timeline has moved it again
struct Moved {
    uint32_t clip = 0;
    float y = 0;
};
Moved g_moved[std::size(kBelow)];
bool g_asked = false;  // the restart asked for is ours

bool OnPage(uint32_t ui) {
    if (R32(flash::kPlayerReady) != 1 || !R32(flash::kPlayer) || R32(ui + kPageReady) != kPageRunning) return false;
    return std::strcmp(static_cast<const char*>(HostPtr(ui + kPageName)), kPage) == 0;
}

// a copy of the restart button, between it and options in the ring
bool AddButton(X86Context& ctx, uint32_t root, uint32_t holder) {
    uint32_t restart = Member(ctx, root, "restartButton");
    uint32_t options = Member(ctx, root, "optionsButton");
    uint32_t ask = Member(ctx, restart, "actionSelectFunction");
    if (!options || !ask) return false;
    uint32_t button = flash::Copy(ctx, holder, "_level4.Main.Restart", kButtonName, kButtonDepth);
    uint32_t field = flash::FindField(button, nullptr);
    if (!field || !flash::Set(ctx, field, "variable", flash::String(ctx, "$RC_CHECKPOINT"))) return false;
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    if (!flash::Button(ctx, button, restart) || !flash::Set(ctx, button, "actionSelectFunction", ask)) return false;
    flash::Link(ctx, restart, button);
    flash::Link(ctx, button, options);
    return true;
}

void Tick(X86Context& ctx, uint32_t ui) {
    uint32_t root = flash::Level(flash::kMenuLevel);
    uint32_t holder = Member(ctx, root, "Main");
    if (!flash::IsClip(Member(ctx, holder, "Restart"))) return;
    if (R32(ui + kPageLeaving) || R32(ui + kPageAsked) == 1) return;
    uint32_t button = Member(ctx, holder, kButtonName);
    if (!button) {
        if (!AddButton(ctx, root, holder)) LOG_FIRST_AS(LOGE, 1, "load checkpoint: no button on the pause menu");
        return;
    }
    if (!InputTaken(ui) || R32(ui + kMenuInput) != kInputConfirm) return;
    g_asked = Member(ctx, Member(ctx, root, "MyMenu"), "mFocusButton") == button;
}

void MoveDown(uint32_t clip, Moved& moved) {
    if (!clip) return;
    float& y = G<float>(clip + flash::kClipY);
    if (moved.clip == clip && moved.y == y) return;
    y += kPitch;
    moved = {clip, y};
}

// the button keeps its place under restart as the page slides, what was there goes down a row
void MoveRows(X86Context& ctx) {
    uint32_t holder = Member(ctx, flash::Level(flash::kMenuLevel), "Main");
    uint32_t button = Member(ctx, holder, kButtonName);
    uint32_t restart = Member(ctx, holder, "Restart");
    if (!button || !restart) return;
    G<float>(button + flash::kClipX) = G<float>(restart + flash::kClipX);
    G<float>(button + flash::kClipY) = G<float>(restart + flash::kClipY) + kPitch;
    std::memcpy(HostPtr(button + flash::kClipColours), HostPtr(restart + flash::kClipColours), flash::kColoursSize);
    for (size_t i = 0; i < std::size(kBelow); i++) MoveDown(Member(ctx, holder, kBelow[i]), g_moved[i]);
}

}  // namespace

// ebp the front end, after the cursor's input and before the Flash player runs the page's script
void CheckpointButton(X86Context& ctx, uint8_t*) {
    if (!G<uint8_t>(kHasCheckpoint) || !OnPage(ctx.ebp)) return;
    X86Context saved = ctx;
    Tick(ctx, ctx.ebp);
    ctx = saved;
}

// ebp the front end, after the Flash player's tick: the timeline has just put the stock clips in their places
void CheckpointRows(X86Context& ctx, uint8_t*) {
    if (!OnPage(ctx.ebp)) return;
    X86Context saved = ctx;
    MoveRows(ctx);
    ctx = saved;
}

// edi the game, in RestartLevel (0x124250) before it forgets the checkpoint; true skips that
bool StartFromCheckpoint(X86Context& ctx, uint8_t*) {
    if (!g_asked) return false;
    g_asked = false;
    uint32_t unit = R32(kCheckpointUnit);
    G<uint8_t>(ctx.edi + kGameUnit) = uint8_t(unit);
    LOGR("load checkpoint: unit %u", unit);
    return true;
}

namespace game {

// prompts.cpp's string lookup: the button's text, and restart's question while it is ours; 0 for none
uint32_t CheckpointText(uint32_t id) {
    const char* text = nullptr;
    if (id == kButtonText || (g_asked && id == kRestartTitle)) text = "load checkpoint";
    if (g_asked && id == kRestartWarning) {
        text = "Progress since the last checkpoint will be lost!  are you sure you want to load it?";
    }
    return text ? flash::Text(app::Ui(text, false).c_str()) : 0;
}

}  // namespace game
