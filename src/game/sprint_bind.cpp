// SPRINT on the controller's CUSTOM SETUP page while the option is on, for any button but a stick's directions. Its
// action is one the game's layouts keep on the black button and nothing reads
#include <cstring>
#include <map>

#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "common/translations.h"
#include "game/flash.h"
#include "game/gun.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

namespace {

constexpr uint32_t kSprintAction = 26;
constexpr uint32_t kNoButton = 28;  // one past the pad's inputs
constexpr uint32_t kBlackButton = 20;
constexpr uint32_t kInputValues = 0x44;  // floats, in the pad's inputs

constexpr uint32_t kLayoutChosen = 0x2F4154;
constexpr uint32_t kCustomLayout = 4;

// what the page offers a button, 12 bytes each: an action, a second one or -1, the name of its text
constexpr uint32_t kChoiceSize = 12;
constexpr uint32_t kFaceChoices = 0x5629D8;  // the face buttons', with every action
constexpr uint32_t kChoices = 0x562A80;

constexpr char kSprintName[] = "FE_ACTION_SPRINT";
constexpr uint32_t kSprintText = 0x6C3A89C7;  // its string id

// the pad input an action is on
uint32_t ButtonOf(uint32_t action) { return R32(R32(kActionMap) + action * 4); }

// a list the page is about to look through, with sprint at its end
void AddSprint(uint32_t& choices, uint32_t& count) {
    if (!game::Opt().sprint || (choices != kChoices && choices != kFaceChoices)) return;
    static std::map<uint32_t, uint32_t> longer;
    uint32_t& list = longer[choices];
    if (!list) {
        list = mem::AllocSystem((count + 1) * kChoiceSize);
        std::memcpy(HostPtr(list), HostPtr(choices), count * kChoiceSize);
        uint32_t sprint = list + count * kChoiceSize;
        W32(sprint, kSprintAction);
        W32(sprint + 4, ~0u);
        W32(sprint + 8, flash::Text(kSprintName));
    }
    choices = list;
    count++;
}

}  // namespace

// the keyboard presses the default layout's buttons
bool sprint::Held(uint32_t inputs) {
    uint32_t button = input::KeyboardActive() ? kBlackButton : ButtonOf(kSprintAction);
    return button < kNoButton && G<float>(inputs + kInputValues + button * 4) > 0.1f;
}

// the page opens: edi an action on the button at hand, esi the button's choices, edx how many. The page shows the last
// one it finds. An action that sprint pushed off its button is still on it in the map, so skip that one
void LoadSprintBind(X86Context& ctx, uint8_t*) {
    if (ctx.edi == kSprintAction) AddSprint(ctx.esi, ctx.edx);
    if (game::Opt().sprint && ctx.edi > kSprintAction && ButtonOf(ctx.edi) == ButtonOf(kSprintAction)) ctx.edx = 0;
}

// a button's action is changed: esi its choices, ecx how many
void ChangeSprintBind(X86Context& ctx, uint8_t*) { AddSprint(ctx.esi, ctx.ecx); }

// a custom layout is kept: each button writes itself to its action, so sprint has none until one does
void KeepSprintBind(X86Context&, uint8_t*) {
    if (!game::Opt().sprint || R32(kLayoutChosen) != kCustomLayout) return;
    W32(R32(kActionMap) + kSprintAction * 4, kNoButton);
}

namespace game {

// prompts.cpp's string lookup
uint32_t SprintText(uint32_t id) { return id == kSprintText ? flash::Text(app::Ui("sprint", false).c_str()) : 0; }

}  // namespace game
