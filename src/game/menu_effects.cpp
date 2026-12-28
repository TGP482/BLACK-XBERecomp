#include "game/menu_effects.h"

#include <cstdio>
#include <cstring>

#include "game/layout.h"

using namespace kernel;
using namespace layout;
using flash::Member;

namespace {

// a line that runs around the buttons: its depth in Main.TextAnim and how far left and right it goes
struct Line {
    int depth;
    float left;
    float right;
};
struct Lines {
    const char* page;
    float top;     // the row above the buttons, the stock path only changes below it
    float bottom;
    Line line[2];  // the dash, then the tick
};
constexpr Lines kLines[] = {
    {"optionsmenuxbox", -118.6f, 57.7f, {{37, -28.2f, 251.75f}, {39, -20.8f, 259.15f}}},
    {"blacktitlemenu2", -106.6f, -41.0f, {{9, -30.7f, 229.0f}, {11, -35.5f, 234.0f}}},
    {"blacktitlemenu", -112.3f, -9.5f, {{13, -43.3f, 213.7f}, {15, -38.1f, 217.9f}}},
};

// where a line was put, to tell when the timeline has moved it again
struct Placed {
    uint32_t clip = 0;
    float x = 0;
    float y = 0;
};

effects::Path g_path;
Placed g_placed[2];

const Lines* FindLines(const char* page) {
    for (const Lines& lines : kLines)
        if (_stricmp(page, lines.page) == 0) return &lines;
    return nullptr;
}

void MoveLine(const Lines& lines, const Line& line, uint32_t clip, Placed& placed) {
    float& x = G<float>(clip + flash::kClipX);
    float& y = G<float>(clip + flash::kClipY);
    if (placed.clip == clip && placed.x == x && placed.y == y) return;
    if (g_path.mirrored) x = line.left + line.right - x;
    x += (x - line.left) / (line.right - line.left) * g_path.wider;
    float taller = (g_path.bottom - lines.top) / (lines.bottom - lines.top);
    if (y > lines.top) y = lines.top + (y - lines.top) * taller;
    placed = {clip, x, y};
}

void Move(X86Context& ctx, uint32_t ui) {
    const char* page = static_cast<const char*>(HostPtr(ui + kPageName));
    if (!g_path.page || std::strcmp(page, g_path.page) != 0) return;
    const Lines* lines = FindLines(page);
    uint32_t holder = Member(ctx, Member(ctx, flash::Level(flash::kMenuLevel), "Main"), "TextAnim");
    if (!lines || !holder) return;
    for (int i = 0; i < 2; i++)
        if (uint32_t clip = flash::ChildAt(holder, lines->line[i].depth)) {
            MoveLine(*lines, lines->line[i], clip, g_placed[i]);
        }
}

}  // namespace

namespace effects {

void SetPath(const Path& path) { g_path = path; }

uint32_t CopyFlash(X86Context& ctx, uint32_t holder, uint32_t flash, const char* name, int depth, float y) {
    // it has no name of its own to be found by
    if (!flash || !flash::Set(ctx, holder, "RC_Flash", flash)) return 0;
    char number[12];
    std::snprintf(number, sizeof(number), "%d", depth);
    ctx.eax = flash::Text("_level4.Main.TextAnim.RC_Flash");
    uint32_t function = flash::Text("duplicateMovieClip");
    CallGuest(ctx, flash::kCall, {function, 0, 2, flash::Text(name), flash::Text(number)});
    uint32_t copy = Member(ctx, holder, name);
    if (flash::Type(copy) != flash::kSprite) return 0;
    G<float>(copy + flash::kClipY) = y;
    return copy;
}

}  // namespace effects

// ebp the front end, after the Flash player's tick: the timeline has just put the lines on their stock path
void MenuLines(X86Context& ctx, uint8_t*) {
    X86Context saved = ctx;
    Move(ctx, ctx.ebp);
    g_path.page = nullptr;
    ctx = saved;
}
