// SKIP INTROS: the front end opens on the main menu. The logos, press start, the credits and the intro film are never
// loaded, and what the game took from them is done here: the player's pad, the profile check and the menu music.
#include "common/options.h"
#include "core/log.h"
#include "game/layout.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

namespace {

// front end
constexpr uint32_t kEntry = 0x48;       // 0 at boot, else the page to come back to
constexpr uint32_t kMenuMusic = 0xD4D;  // set by the intro film: the main menu starts its music

constexpr uint32_t kPads = 0x2D45E8;
constexpr uint32_t kFirstController = 0x518;  // in the pads
constexpr uint32_t kControllerBound = 8;
constexpr uint32_t kGameController = 0x21060;  // the player's, in the game object
constexpr uint32_t kActionMap = 0x2F3BD4;
constexpr uint32_t kGameActionMap = 0x20174;

constexpr uint32_t kBootCheckProfile = 0x113550;  // press start's own confirm: finds and loads the profile

// as the game does for the pad that presses start (0x11A7B6), here the one the keyboard is on
void BindController(uint32_t game_object) {
    uint32_t controller = R32(kPads) + kFirstController;
    W32(game_object + kGameController, controller);
    G<uint8_t>(controller + kControllerBound) = 1;
    W32(kActionMap, game_object + kGameActionMap);
}

}  // namespace

// ebx the front end, about to ask for its first page; true once the profile check runs in its place
bool SkipToMenu(X86Context& ctx, uint8_t*) {
    if (!game::Opt().skip_intros || R32(ctx.ebx + kEntry)) return false;
    LOGI("skip intros: straight to the profile check");
    BindController(R32(kGame));
    G<uint8_t>(ctx.ebx + kMenuMusic) = 1;
    X86Context saved = ctx;
    CallGuest(ctx, kBootCheckProfile, {});
    ctx = saved;
    return true;
}

// the boot's profile check is over: the main menu in place of the credits
bool SkipCredits(X86Context&, uint8_t*) { return game::Opt().skip_intros; }
