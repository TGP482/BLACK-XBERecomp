// The title menu's own buttons. LOAD MISSION opens the mission select, as continue mission did before it loaded the
// last save (checkpoints.cpp); options and the profile move down a row. QUIT, as the SCDA recomp has, opens the game's
// ConfirmWarning page with its unused "are you sure you want to quit?" text. Yes closes the window, No goes back.
// Back on the title menu, which did nothing on the console, opens the same page. The page is the pause menu's and
// plays PAudio's sound ids, which the front end's FEAudio bank holds other sounds under, so they are mapped.
#include <cstring>
#include <iterator>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/menu_effects.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
using flash::Member;

namespace {

// ConfirmWarning's title and message, text bindings as SetupConfirmWarning (0x11A660) fills them
constexpr uint32_t kConfirmTitle = 0x2EC600;
constexpr uint32_t kConfirmMessage = 0x2EC8F8;
constexpr uint32_t kSetBindingText = 0x11A4A0;  // eax binding, ebx UTF-8 text
constexpr uint32_t kStrings = 0x2D45D8;
constexpr uint32_t kLookup = 0x1F3A80;   // thiscall strings (string id): UTF-8 text, 0 before they load
constexpr uint32_t kQuitId = 0x4A8272D7;         // FE_QUIT
constexpr uint32_t kQuitQuestionId = 0x50756353;  // "are you sure you want to quit?"

constexpr char kConfirmPage[] = "ConfirmWarning";
constexpr float kPitch = 25.0f;  // between the stock buttons

// buttons under the stock ones: their clips, the flashes on them and the first one's depth, the others' over it
constexpr const char* kAdded[] = {"RC_Button0", "RC_Button1"};
constexpr const char* kFlashes[] = {"RC_Flash0", "RC_Flash1"};
constexpr int kMostAdded = int(std::size(kAdded));
constexpr int kButtonDepth = 100;
constexpr int kFlashDepth = kButtonDepth + kMostAdded;

struct Entry {
    const char* text;
    const char* page;  // the page it opens
};
constexpr Entry kQuit = {"$FE_QUIT", kConfirmPage};
constexpr Entry kNone = {};

// a stock button that takes another's place in the list
struct Renamed {
    const char* button;
    const char* clip;
    Entry entry;
};

struct TitleMenu {
    const char* page;
    const char* last_clip;  // in Main.TextAnim, ours goes under it
    const char* first;      // the ring's first and last button objects
    const char* last;
    int flash;    // the last button's flash in Main.TextAnim, its depth and the frame it plays from
    int flash_frame;
    int added;  // how many go under the last
    Entry add[kMostAdded];
    int renamed;
    Renamed rename[2];
};
// as the game loads them (0x1F8BF2, 0x1F8C04); longest name first, they are compared by prefix
constexpr TitleMenu kTitleMenus[] = {
    {"blacktitlemenu2", "options_text", "startButton", "optionsButton", 7, 46, 1, {kQuit, kNone}, 0, {}},
    {"blacktitlemenu", "operatorprofile_text", "continueButton", "profileButton", 11, 49,
     2, {{"$FE_OPERATORPROFILE", "OperatorProfile"}, kQuit},
     2, {{"optionsButton", "options_text", {"$RC_LOADMISSION", "MissionModeSelect"}},
         {"profileButton", "operatorprofile_text", {"$FE_OPTIONS", "OptionsMenuXbox"}}}},
};

// FEAudio's id for each PAudio id, by the clip that plays it: Select, Open, Error, Change, Close, Back
constexpr uint32_t kFrontEndSound[] = {8, 6, 7, 10, 5, 4};
constexpr uint32_t kSoundArg = 4;  // the Flash sound callback's id, cdecl

const TitleMenu* g_return = &kTitleMenus[1];  // the title menu No goes back to
bool g_confirm_ready = false;  // the page's No and back lead there
bool g_quitting = false;
bool g_reported = false;  // a failure is logged once

// page names differ in case between the game and the scripts
bool HasPrefix(const char* text, const char* prefix) { return _strnicmp(text, prefix, std::strlen(prefix)) == 0; }

const TitleMenu* FindTitleMenu(const char* page) {
    for (const TitleMenu& menu : kTitleMenus)
        if (HasPrefix(page, menu.page)) return &menu;
    return nullptr;
}

bool InFrontEnd() {
    uint32_t game = R32(kGame);
    return game && R32(game + kGameState) == game + kFrontEnd;
}

void SetConfirmText(X86Context& ctx, uint32_t binding, uint32_t id) {
    ctx.ecx = R32(kStrings);
    uint32_t text = CallGuest(ctx, kLookup, {id});
    ctx.eax = binding;
    ctx.ebx = text;
    CallGuest(ctx, kSetBindingText, {});
}

// the button and its text lead to the entry's page
bool SetEntry(X86Context& ctx, uint32_t button, uint32_t clip, const Entry& entry) {
    uint32_t field = flash::FindField(clip, nullptr);
    if (!button || !field || !flash::Set(ctx, field, "variable", flash::String(ctx, entry.text))) return false;
    return flash::Set(ctx, button, "actionSelectPage", flash::String(ctx, entry.page));
}

// it keeps its place under the last stock button, which the page fades in
void Follow(uint32_t button, uint32_t lead, int row) {
    G<float>(button + flash::kClipX) = G<float>(lead + flash::kClipX);
    G<float>(button + flash::kClipY) = G<float>(lead + flash::kClipY) + kPitch * float(row + 1);
    std::memcpy(HostPtr(button + flash::kClipColours), HostPtr(lead + flash::kClipColours), flash::kColoursSize);
}

// the step that failed, null once the buttons are in; back asks the quit question too
const char* AddButtons(X86Context& ctx, const TitleMenu& title, uint32_t root, uint32_t holder, uint32_t lead) {
    uint32_t first = Member(ctx, root, title.first);
    uint32_t above = Member(ctx, root, title.last);
    uint32_t menu = Member(ctx, root, "MyMenu");
    if (!first || !above || !menu) return "find";
    std::string from = std::string("_level4.Main.TextAnim.") + title.last_clip;
    uint32_t buttons[kMostAdded] = {};
    for (int i = 0; i < title.added; i++) {
        buttons[i] = flash::Copy(ctx, holder, from.c_str(), kAdded[i], kButtonDepth + i);
        if (!SetEntry(ctx, buttons[i], buttons[i], title.add[i])) return "copy";
        Follow(buttons[i], lead, i);
    }
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (int i = 0; i < title.added; i++) {
        if (!flash::Button(ctx, buttons[i], first)) return "button";
        flash::Link(ctx, above, buttons[i]);
        above = buttons[i];
    }
    flash::Link(ctx, above, first);
    for (int i = 0; i < title.renamed; i++) {
        const Renamed& r = title.rename[i];
        if (!SetEntry(ctx, Member(ctx, root, r.button), Member(ctx, holder, r.clip), r.entry)) return "rename";
    }
    return flash::Set(ctx, menu, "mstrPageBack", flash::String(ctx, kConfirmPage)) ? nullptr : "back";
}

// each shows and flashes after the one above it, and the lines around the buttons take them in
void PlayEffects(X86Context& ctx, const char* page, const TitleMenu& title, uint32_t holder) {
    for (int i = 0; i < title.added; i++) {
        uint32_t button = Member(ctx, holder, kAdded[i]);
        if (!button) return;
        float y = G<float>(button + flash::kClipY);
        effects::SetPath({page, y + effects::kLinesDrop});
        int late = flash::Frame(holder) - title.flash_frame - effects::kFlashStep * (i + 1);
        if (late < 0) G<float>(button + flash::kClipColours) = 0.0f;
        if (late < 0 || late >= effects::kFlashWindow || Member(ctx, holder, kFlashes[i])) continue;
        effects::CopyFlash(ctx, holder, flash::ChildAt(holder, title.flash), kFlashes[i], kFlashDepth + i, y);
    }
}

void ReportOnce(const char* page, const char* what) {
    if (g_reported) return;
    g_reported = true;
    LOGE("title menu: %s, %s failed", page, what);
}

void UpdateButtons(X86Context& ctx, uint32_t ui, const TitleMenu& title, uint32_t root) {
    uint32_t holder = Member(ctx, Member(ctx, root, "Main"), "TextAnim");
    uint32_t lead = Member(ctx, holder, title.last_clip);
    // none until Main places TextAnim
    if (!flash::IsClip(lead)) return;
    if (Member(ctx, holder, kAdded[0])) {
        for (int i = 0; i < title.added; i++) {
            if (uint32_t button = Member(ctx, holder, kAdded[i])) Follow(button, lead, i);
        }
        PlayEffects(ctx, static_cast<const char*>(HostPtr(ui + kPageName)), title, holder);
        return;
    }
    if (R32(ui + kPageLeaving) || R32(ui + kPageAsked) == 1) return;
    const char* failed = AddButtons(ctx, title, root, holder, lead);
    if (failed) {
        ReportOnce(title.page, failed);
    } else {
        LOGI("title menu: buttons added to %s", title.page);
    }
}

// as the question is asked, before the page loads and reads its text
void ApplyQuestion(X86Context& ctx, uint32_t ui, const TitleMenu& title) {
    const char* target = static_cast<const char*>(HostPtr(ui + kTargetPage));
    if (R32(ui + kPageAsked) != 1 || !HasPrefix(target, kConfirmPage)) return;
    SetConfirmText(ctx, kConfirmTitle, kQuitId);
    SetConfirmText(ctx, kConfirmMessage, kQuitQuestionId);
    g_return = &title;
}

// No and back lead to the title menu; the page took them from what the last pause menu left, or none
bool PointBack(X86Context& ctx, uint32_t root) {
    uint32_t menu = Member(ctx, root, "MyMenu");
    uint32_t no = Member(ctx, root, "noButton");
    if (!menu || !no) return false;
    return flash::Set(ctx, no, "actionSelectPage", flash::String(ctx, g_return->page)) &&
           flash::Set(ctx, menu, "mstrPageBack", flash::String(ctx, g_return->page));
}

// Yes is answered here and its input taken, so the game code a pause menu left on it never runs
void UpdateConfirm(X86Context& ctx, uint32_t ui, uint32_t root) {
    if (!g_confirm_ready) g_confirm_ready = PointBack(ctx, root);
    if (R32(ui + kPageLeaving) || R32(ui + kPageAsked) == 1 || !InputTaken(ui)) return;
    if (R32(ui + kMenuInput) != kInputConfirm) return;
    uint32_t yes = Member(ctx, root, "yesButton");
    uint32_t focus = Member(ctx, Member(ctx, root, "MyMenu"), "mFocusButton");
    if (!yes || focus != yes) return;
    W32(ui + kMenuInput, 0);
    if (g_quitting) return;
    g_quitting = true;
    LOGI("quit: closing the window");
    PostMessageW(static_cast<HWND>(app::Window()), WM_CLOSE, 0, 0);
}

void Tick(X86Context& ctx, uint32_t ui) {
    const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
    bool confirm = HasPrefix(page, kConfirmPage) && InFrontEnd();
    if (!confirm) g_confirm_ready = false;
    if (R32(flash::kPlayerReady) != 1 || !R32(flash::kPlayer) || R32(ui + kPageReady) != kPageRunning) return;
    uint32_t root = flash::Level(flash::kMenuLevel);
    if (!root) return;
    if (const TitleMenu* title = FindTitleMenu(page)) {
        UpdateButtons(ctx, ui, *title, root);
        ApplyQuestion(ctx, ui, *title);
    }
    if (confirm) UpdateConfirm(ctx, ui, root);
}

}  // namespace

// ebp the front end, after the cursor's input and before the Flash player runs the page's script
void ExitMenu(X86Context& ctx, uint8_t*) {
    X86Context saved = ctx;
    Tick(ctx, ctx.ebp);
    ctx = saved;
}

// the Flash sound callback 0x11A610, before it plays the id
void ExitMenuSounds(X86Context& ctx, uint8_t*) {
    uint32_t ui = R32(kUi);
    const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
    if (!HasPrefix(page, kConfirmPage) || !InFrontEnd()) return;
    uint32_t arg = ctx.esp + kSoundArg;
    uint32_t id = R32(arg);
    if (id >= 1 && id <= std::size(kFrontEndSound)) W32(arg, kFrontEndSound[id - 1]);
}
