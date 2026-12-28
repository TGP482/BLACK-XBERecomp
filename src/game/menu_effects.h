#pragma once
// What a menu page plays as it opens: a dash and a tick that run around its buttons, and a flash on each of them
#include <cstdint>

#include "game/flash.h"

namespace effects {

// a button shows and flashes this many frames after the one above it, and its flash plays for the next few
constexpr int kFlashStep = 3;
constexpr int kFlashWindow = 5;
constexpr float kLinesDrop = 25.0f;  // from the last button down to where the lines end

// how the lines run on the page shown, asked for each tick
struct Path {
    const char* page = nullptr;
    float bottom = 0;       // where they end, in the buttons' clip
    float wider = 0;        // than stock, to the right
    bool mirrored = false;  // the pages under the options run them the other way round
};
void SetPath(const Path& path);

// a copy of one of the page's flashes, playing from its start at y
uint32_t CopyFlash(X86Context& ctx, uint32_t holder, uint32_t flash, const char* name, int depth, float y);

}  // namespace effects
