// Recomp settings in the game's own options menus: RECOMP SETTINGS, MOUSE AND KEYBOARD and CONTROLLER buttons under
// the stock ones load the page again with the F10 panel's rows in their place. A row is two copies of a stock button
// clip, its name and its value; the name's copy stands in for the script's button object, so the script moves the
// focus and the cursor works. On the pause menu's options our buttons take the prompts' rows: the select prompt goes,
// copies of the confirm and back prompts sit side by side below. A volume shows the game's own slider.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "common/menu.h"
#include "common/mouse_keyboard.h"
#include "common/translations.h"
#include "core/log.h"
#include "game/flash.h"
#include "game/layout.h"
#include "game/menu_effects.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
using app::rows::Row;
using flash::Button;
using flash::Copy;
using flash::Find;
using flash::FindField;
using flash::Focus;
using flash::Link;
using flash::Member;
using flash::Members;
using flash::Method;
using flash::Set;
using flash::String;
using flash::Text;

namespace {

constexpr uint32_t kHashTable = 0x2AC908;
const char* const kCaptions[] = {"RECOMP SETTINGS", "MOUSE AND KEYBOARD", "CONTROLLER"};
constexpr int kEntries = int(std::size(kCaptions));
constexpr int kSlots = 8;
constexpr int kDepth = 100;
constexpr int kFlashDepth = 200;  // over the rows
constexpr int kEscape = 0x1B;
constexpr int kSettingsMode = 1;  // a page's mode: 0 our buttons, else the caption shown plus one
constexpr int kPrompts = 2;

// the selection bar, Main.ButtonSelector: its parts by depth; once shown it stops on frame 10, its data's frame 9
constexpr int kBarRest = 9;
constexpr int kBarBox = 1;
constexpr int kBarLine = 5;
constexpr int kBarTick = 7;
constexpr int kBarScan = 11;
constexpr float kBarLeft = -5.0f;  // the box's left end and the left tick
constexpr float kTickGap = 10.0f;  // past the end of the widest value
constexpr float kNameGap = 12.0f;  // between the widest name and the values
constexpr float kEdgeGap = 10.0f;  // between the bar's right end and the screen's

// TextAnim's flashes on the stock rows as the page opens, by depth: an 8 wide square scaled 30 about x 112.3
constexpr int kFlashFirst = 9;
constexpr int kFlashLast = 21;
constexpr float kFlashLeft = -7.7f;
constexpr float kFlashWidth = 240.0f;
constexpr float kFlashRise = 0.75f;  // over its row
constexpr int kStockRows = 4;
constexpr int kFirstFlashFrame = 46;
constexpr float kLinesRight = 259.15f;  // the tick that runs around the rows, at its furthest right
constexpr float kHolderX = 319.4f;      // TextAnim on the stage once the page has slid in

// a volume's slider, as the game's: bullets in a row, lit up to the value. One is a step
constexpr char kBullet[] = "g_Bullet_White";
constexpr int kBullets = 25;
constexpr float kBulletScale = 0.6f;
constexpr float kBulletGap = 10.0f * kBulletScale;
constexpr float kBulletLeft = 3.0f * kBulletScale;
constexpr float kUnlit[] = {112 / 255.0f, 145 / 255.0f, 124 / 255.0f};

// the rows' font, as the name entry's caret measures it
constexpr uint32_t kFindFont = 0x13CD0;   // stdcall (game object, name): a font
constexpr uint32_t kFontName = 0x28E63C;  // "Eurostile LT Std"
constexpr float kTextHeight = 15.0f;      // the stock buttons' text fields
constexpr float kTextLeft = 2.0f;         // the text field in its button's label clip

// the stock bar on frame 10: its box's x scale, the x of its right tick, right line and Scan
struct Bar {
    float box;
    float tick;
    float line;
    float scan;
};

// an options page of the game
struct Host {
    const char* page;
    const char* holder;        // the clip in Main its buttons are in, null for Main
    const char* button;        // a stock button, copied for ours
    const char* under;         // the clip our buttons go under, the first this far down
    float drop;
    const char* first;         // the first and last button objects of its ring
    const char* last;
    // the rows, from the stock button
    float pitch;
    float left;                // the stock button on the stage once the page has slid in
    float name_x;
    float value_x;
    float scale;
    float lit;                 // the name's scale once focused, its HighlightFrame
    const char* hint;          // the string of a prompt our buttons take the place of
    const char* stock[14];     // what the rows take the place of
    Bar bar;
    // prompts our buttons push down, copied in a row below them: x of each and y, from the stock clip
    const char* prompts[kPrompts];
    float prompt_x[kPrompts];
    float prompt_y;
    bool flashes;  // TextAnim flashes a box on each stock row
    const char* bullets;  // a clip in Main that came with the movie the slider's bullets are in
};
constexpr Host kHosts[] = {
    {"OptionsMenuXbox", "TextAnim", "_level4.Main.TextAnim.ControllerSetup_Text", "Playerprofile_Text", 25.0f,
     "controllerButton", "Playerprofile", 25.0f, 301.1f, 0.0f, 185.0f, 0.9f, 1.1f, nullptr,
     {"ControllerSetup_Text", "SoundSetup_Text", "PictureSetup_Text", "Playerprofile_Text"},
     {1.0f, 245.0f, 445.0f, -5.0f}, {}, {}, 0.0f, true, "ButtonSelector"},
    {"PauseMenuOptionXbox", nullptr, "_level4.Main.ToggleCrouch", "ToggleCrouch", 222.0f,
     "toggleCrouchButton", "musicVolumeButton", 27.0f, 216.0f, 0.0f, 245.0f, 1.0f, 1.0f, "$FE_SELECT",
     {"ToggleCrouch", "ToggleCrouchOn_Text", "ToggleCrouchOff_Text", "InvertLook", "InvertLookOn_Text",
      "InvertLookOff_Text", "Vibration", "VibrationOn_Text", "VibrationOff_Text", "SFXVolume", "Sound_Volume",
      "MusicVolume", "Music_Volume"},
     {1.4f, 343.55f, 443.55f, 168.35f},
     // stage y 458 under the third button's bar (to 441), the screen ends at 480
     {"_level4.Main.ConfirmPrompt", "_level4.Main.BackPrompt"}, {-16.0f, 164.0f}, 306.0f, false, "Sound_Volume"},
};

// a text the page shows from here: its string id, the text, the data of the field showing it
struct Field {
    uint32_t id;
    uint32_t text;
    uint32_t data;
};
enum { kTitle, kEntry, kName = kEntry + kEntries, kValue = kName + kSlots, kFields = kValue + kSlots };
constexpr uint32_t kFieldSize = 64;
Field g_fields[kFields];

struct Page {
    const Host* host = nullptr;
    int mode = -1;  // 0 the stock buttons and ours, 1 and 2 the rows of each caption
    bool failed = false;
    uint32_t first = 0;  // our first clip
    uint32_t lead = 0;   // the stock clip ours keep their places from
    uint32_t entry[kEntries] = {};
    uint32_t prompt[kPrompts] = {};
    uint32_t name[kSlots] = {};
    uint32_t value[kSlots] = {};
    uint32_t flash[kSlots] = {};  // copies for the rows past the stock ones
    size_t slots = 0;
    size_t top = 0;
    int slider = -1;        // the row with a slider for its value, its page never scrolls
    int slider_value = -1;  // percent, as the cursor's code last saw it
    float value_x = 0;      // the values' column, past the widest name
    float value_width = 0;  // the widest value, at a text scale of 1
    float scale = 1;        // the rows' text
    std::vector<const Row*> rows;  // null restores the defaults
    int capture = 0;  // a key binding: 1 the keys come up, 2 the next key binds or Escape leaves, 3 they come up again
    size_t bind = 0;  // its row
};
Page g_page;     // game thread
int g_next = 0;  // the mode of the page being loaded
int g_last = 0;  // the mode before it, whose button takes the focus back
const Row* g_group = nullptr;  // the settings' category shown, null for the list of them

// the id of a string by its name
uint32_t Hash(const char* text) {
    uint32_t h = ~0u;
    for (; *text; text++) h = uint32_t(int32_t(h) >> 8) ^ R32(kHashTable + ((h ^ uint8_t(*text)) & 0xFF) * 4);
    return h;
}

// that field shows field n from now on
bool Show(X86Context& ctx, int n, uint32_t clip, const char* shows = nullptr, const char* text = nullptr) {
    Field& f = g_fields[n];
    char name[16];
    std::snprintf(name, sizeof(name), "$RC_%d", n);
    if (!f.text) {
        f.id = Hash(name + 1);
        f.text = mem::AllocSystem(kFieldSize);
        G<char>(f.text) = 0;
    }
    uint32_t field = FindField(clip, shows);
    if (!field) return false;
    f.data = R32(field + flash::kClipData);
    if (text) std::snprintf(static_cast<char*>(HostPtr(f.text)), kFieldSize, "%s", text);
    return Set(ctx, field, "variable", String(ctx, name));
}

void Write(Field& f, const std::string& text) {
    char* shown = static_cast<char*>(HostPtr(f.text));
    if (!f.data || std::strncmp(text.c_str(), shown, kFieldSize - 1) == 0) return;
    std::snprintf(shown, kFieldSize, "%s", text.c_str());
    // made again at the next draw
    W32(f.data + flash::kFieldFlags, (R32(f.data + flash::kFieldFlags) & ~1u) | 0x204);
}

void Hide(uint32_t clip) {
    if (flash::IsClip(clip)) W32(clip + flash::kClipFlags, R32(clip + flash::kClipFlags) & ~flash::kClipShown);
}

// the frame of TextAnim a row shows and flashes at, the rows one after another
int FlashFrame(size_t row) { return kFirstFlashFrame + int(row) * effects::kFlashStep; }

// ours keep their places from a stock clip, which the page slides and fades in: x, y, then its colours
void Follow(const Page& p) {
    const Host& h = *p.host;
    int frame = flash::Frame(R32(p.lead + flash::kClipParent));
    auto wait = [&h, frame](uint32_t clip, size_t row) {
        if (clip && h.flashes && frame < FlashFrame(row)) G<float>(clip + flash::kClipColours) = 0.0f;
    };
    auto follow = [&p](uint32_t clip, float x, float y) {
        if (!clip) return;
        G<float>(clip + flash::kClipX) = G<float>(p.lead + flash::kClipX) + x;
        G<float>(clip + flash::kClipY) = G<float>(p.lead + flash::kClipY) + y;
        std::memcpy(HostPtr(clip + flash::kClipColours), HostPtr(p.lead + flash::kClipColours), flash::kColoursSize);
    };
    for (int i = 0; i < kEntries; i++) {
        follow(p.entry[i], 0.0f, h.drop + h.pitch * float(i));
        wait(p.entry[i], size_t(kStockRows + i));
    }
    for (int i = 0; i < kPrompts; i++) follow(p.prompt[i], h.prompt_x[i], h.prompt_y);
    for (int i = 0; i < kSlots; i++) {
        follow(p.name[i], h.name_x, h.pitch * float(i));
        follow(p.value[i], p.value_x, h.pitch * float(i));
        for (uint32_t clip : {p.name[i], p.value[i]}) {
            wait(clip, size_t(i));
            if (!clip) continue;
            G<float>(clip + flash::kClipScaleX) = p.scale;
            G<float>(clip + flash::kClipScaleY) = p.scale;
        }
    }
}

void Sound(X86Context& ctx) {
    ctx.eax = Text("_level4.MyMenu");
    CallGuest(ctx, flash::kCall, {Text("PlayChangeSound"), 0, 0});
}

// the prompts our buttons push down: each hidden, a copy in its place below
bool MovePrompts(X86Context& ctx, uint32_t holder) {
    Page& p = g_page;
    for (int i = 0; i < kPrompts; i++) {
        const char* from = p.host->prompts[i];
        if (!from) continue;
        char name[16];
        std::snprintf(name, sizeof(name), "RC_P%d", i);
        if (!(p.prompt[i] = Copy(ctx, holder, from, name, kDepth + kEntries + i))) return false;
        Hide(Member(ctx, holder, std::strrchr(from, '.') + 1));
    }
    return true;
}

// our buttons under the stock ones, in their ring
bool Entries(X86Context& ctx, uint32_t root, uint32_t holder) {
    Page& p = g_page;
    const Host& h = *p.host;
    uint32_t top = Member(ctx, root, h.first);
    uint32_t above = Member(ctx, root, h.last);
    p.lead = Member(ctx, holder, h.under);
    if (!top || !above || !flash::IsClip(p.lead)) return false;
    for (int i = 0; i < kEntries; i++) {
        char name[16];
        std::snprintf(name, sizeof(name), "RC_E%d", i);
        if (!(p.entry[i] = Copy(ctx, holder, h.button, name, kDepth + i))) return false;
        if (!Show(ctx, kEntry + i, p.entry[i], nullptr, app::Ui(kCaptions[i]).c_str())) return false;
    }
    if (!MovePrompts(ctx, holder)) return false;
    p.first = p.entry[0];
    Follow(p);
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (int i = 0; i < kEntries; i++) {
        if (!Button(ctx, p.entry[i], top)) return false;
        if (!Set(ctx, p.entry[i], "actionSelectPage", String(ctx, h.page))) return false;
        Link(ctx, above, p.entry[i]);
        above = p.entry[i];
    }
    Link(ctx, above, top);
    if (!h.hint) return true;
    for (uint32_t clip = FindField(holder, h.hint); clip; clip = R32(clip + flash::kClipParent))
        if (R32(clip + flash::kClipParent) == holder) Hide(clip);
    return true;
}

// every page shows a list of its categories first
bool Grouped(int mode) { return mode != 0; }

// a grouped page's categories, each a row
bool Listing(const Page& p) { return Grouped(p.mode) && !g_group; }

// the rows of the page's mode
void Fill(Page& p) {
    p.rows.clear();
    size_t count = 0;
    const Row* list = app::rows::Page(p.mode - 1, &count);
    bool listing = Listing(p);
    bool inside = !g_group;
    for (size_t i = 0; i < count; i++) {
        bool heading = list[i].kind == app::rows::Kind::Heading;
        if (g_group && heading) inside = &list[i] == g_group;
        if (heading == listing && inside) p.rows.push_back(&list[i]);
    }
    bool defaults = !Grouped(p.mode) || listing;
    if (p.mode > kSettingsMode && defaults) p.rows.push_back(nullptr);
    p.slots = std::min(p.slots, p.rows.size());
    p.top = 0;
}

void UpdateLayout(X86Context& ctx, Page& p);

void BulletName(char (&name)[8], int i) { std::snprintf(name, sizeof(name), "RC_B%d", i); }

// the bullets in the row's value clip, in place of its text
bool AddSlider(X86Context& ctx, uint32_t root, size_t row) {
    Page& p = g_page;
    uint32_t value = p.value[row];
    uint32_t bullets = Member(ctx, Member(ctx, root, "Main"), p.host->bullets);
    uint32_t text = flash::FirstChild(value);
    if (!flash::IsClip(bullets) || !text) return false;
    std::string button = p.host->button;
    std::string path = button.substr(0, button.rfind('.') + 1) + "RC_V" + std::to_string(row);
    // attachMovie looks a name up in the movie the clip came with: the bullets' for these calls
    uint32_t& movie = G<uint32_t>(flash::Character(value) + flash::kCharacterMovie);
    uint32_t own = movie;
    movie = R32(flash::Character(bullets) + flash::kCharacterMovie);
    char name[8];
    for (int i = 0; i < kBullets; i++) {
        BulletName(name, i);
        ctx.eax = Text(path.c_str());
        uint32_t depth = Text(std::to_string(i).c_str());
        CallGuest(ctx, flash::kCall, {Text("attachMovie"), 0, 3, Text(kBullet), Text(name), depth});
    }
    movie = own;
    for (int i = 0; i < kBullets; i++) {
        BulletName(name, i);
        uint32_t bullet = Member(ctx, value, name);
        if (!flash::IsClip(bullet)) return false;
        G<float>(bullet + flash::kClipX) = kBulletLeft + kBulletGap * float(i);
        G<float>(bullet + flash::kClipScaleX) = kBulletScale;
        G<float>(bullet + flash::kClipScaleY) = kBulletScale;
    }
    // hidden it would still count as part of the slider under the cursor
    Hide(text);
    G<float>(text + flash::kClipScaleX) = 0.0f;
    G<float>(text + flash::kClipScaleY) = 0.0f;
    // what mouse.cpp drags a slider of the game by
    return Set(ctx, value, "mMovieClip", value) && Set(ctx, value, "mChange", flash::Integer(ctx, 100 / kBullets)) &&
           Set(ctx, p.name[row], "mChoiceList", value);
}

void UpdateSlider(X86Context& ctx, Page& p) {
    if (p.slider < 0) return;
    uint32_t value = p.value[p.slider];
    int percent = int(std::lround(app::rows::Slider(*p.rows[size_t(p.slider)]) * 100));
    if (percent == p.slider_value) return;
    p.slider_value = percent;
    Set(ctx, value, "mValue", flash::Integer(ctx, percent));
    char name[8];
    for (int i = 0; i < kBullets; i++) {
        BulletName(name, i);
        uint32_t bullet = Member(ctx, value, name);
        if (!bullet) continue;
        bool lit = (i + 1) * 100 <= percent * kBullets;
        // after the alpha
        for (int c = 0; c < 3; c++) G<float>(bullet + flash::kClipColours + 4 + c * 4) = lit ? 1.0f : kUnlit[c];
    }
}

// the panel's rows in place of the stock buttons
bool Rows(X86Context& ctx, uint32_t root, uint32_t holder, uint32_t menu) {
    Page& p = g_page;
    const Host& h = *p.host;
    uint32_t like = Member(ctx, root, h.first);
    uint32_t nothing = Method(ctx, like, "Select");
    p.lead = Member(ctx, holder, std::strrchr(h.button, '.') + 1);
    if (!nothing || !flash::IsClip(p.lead)) return false;
    p.slots = kSlots;
    Fill(p);
    for (size_t i = 0; i < p.slots; i++) {
        char name[16];
        std::snprintf(name, sizeof(name), "RC_N%d", int(i));
        p.name[i] = Copy(ctx, holder, h.button, name, kDepth + int(i));
        name[3] = 'V';
        p.value[i] = Copy(ctx, holder, h.button, name, kDepth + kSlots + int(i));
        if (!p.name[i] || !p.value[i]) return false;
        if (!Show(ctx, kName + int(i), p.name[i]) || !Show(ctx, kValue + int(i), p.value[i])) return false;
    }
    p.first = p.name[0];
    for (size_t i = 0; i < p.slots; i++) {
        bool slides = p.rows[i] && app::rows::Slider(*p.rows[i]) >= 0;
        if (slides && AddSlider(ctx, root, i)) p.slider = int(i);
        else if (slides) LOGE("options menu: no slider on %s", h.page);
    }
    UpdateLayout(ctx, p);
    Follow(p);
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (size_t i = 0; i < p.slots; i++) {
        // a confirm on a button with no action is a back
        if (!Button(ctx, p.name[i], like)) return false;
        // a category loads the page again, with its rows
        bool set = Listing(p) ? Set(ctx, p.name[i], "actionSelectPage", String(ctx, h.page))
                              : Set(ctx, p.name[i], "actionSelectFunction", nothing);
        if (!set) return false;
        if (i) Link(ctx, p.name[i - 1], p.name[i]);
    }
    for (const char* stock : h.stock)
        if (stock) Hide(Member(ctx, holder, stock));
    Show(ctx, kTitle, holder, "$FE_OPTIONS");
    // back is the options page, not its own back
    Set(ctx, menu, "mfuncFunctionBack", 0);
    Set(ctx, menu, "mstrPageBack", String(ctx, h.page));
    Focus(ctx, p.name[0]);
    return true;
}

std::string NameText(const Row* row) { return app::Ui(row ? row->label : "RESTORE DEFAULTS"); }

// what row i of the page shows as its value
std::string ValueText(const Page& p, size_t i) {
    const Row* row = p.rows[i];
    if ((p.capture == 1 || p.capture == 2) && p.bind == i) return app::Ui("PRESS A KEY");
    if (!row || row->kind == app::rows::Kind::Heading || int(i) == p.slider) return " ";
    std::string value = app::rows::Value(*row);
    // key names as they are
    if (row->kind == app::rows::Kind::Bind && value != "UNBOUND") return value;
    return app::Ui(value);
}

uint32_t Glyph(uint32_t font, uint16_t code) {
    uint32_t glyph = R32(font + kFontGlyphs + (code & 0x7F) * 4);
    uint32_t last = R32(font + kFontLastGlyph);
    if (!glyph) return last;
    for (int left = 256; G<uint16_t>(glyph + kGlyphCode) != code && glyph != last && left; left--) glyph += kGlyphSize;
    return glyph;
}

// UTF-8 text's characters, as the font codes its glyphs
std::vector<uint16_t> Codes(const std::string& text) {
    std::vector<uint16_t> codes;
    for (size_t i = 0; i < text.size(); i++) {
        uint8_t c = uint8_t(text[i]);
        if (c >= 0xE0 && i + 2 < text.size()) {
            codes.push_back(uint16_t((c & 0x0F) << 12 | (text[i + 1] & 0x3F) << 6 | (text[i + 2] & 0x3F)));
            i += 2;
        } else if (c >= 0xC0 && i + 1 < text.size()) {
            codes.push_back(uint16_t((c & 0x1F) << 6 | (text[i + 1] & 0x3F)));
            i++;
        } else {
            codes.push_back(c);
        }
    }
    return codes;
}

// a text's width at a height of 1, as 0xC3AF0
float Measure(uint32_t font, const std::string& text) {
    std::vector<uint16_t> codes = Codes(text);
    if (!font || codes.empty()) return 0.0f;
    uint32_t glyph = Glyph(font, codes[0]);
    float x = -G<float>(glyph + kGlyphLeft);
    for (size_t i = 1; i < codes.size(); i++) {
        x += G<float>(glyph + kGlyphAdvance);
        glyph = Glyph(font, codes[i]);
    }
    float spacing = R32(glyph + kGlyphSpaced) ? G<float>(font + kFontSpacing) : 1.0f;
    float end = x + G<float>(glyph + kGlyphLeft) + G<float>(glyph + kGlyphWidth) * spacing;
    return G<float>(font + kFontScale) * end;
}

float ScreenRight() { return 640.0f + G<float>(kStageX); }

// The values are in the stock column, further right when a focused name would run into it. The text shrinks when the
// widest row would leave the screen, which is no wider than the 640 stage on a 4:3 output
void UpdateLayout(X86Context& ctx, Page& p) {
    const Host& h = *p.host;
    uint32_t font = CallGuest(ctx, kFindFont, {R32(kGame), kFontName});
    // capture text left out so the bar keeps its width while a key is bound
    Page shown = p;
    shown.capture = 0;
    float name = 0.0f;
    float value = 0.0f;
    for (size_t i = 0; i < p.rows.size(); i++) {
        name = std::max(name, Measure(font, NameText(p.rows[i])));
        value = std::max(value, Measure(font, ValueText(shown, i)));
    }
    if (p.slider >= 0) value = std::max(value, kBulletGap * kBullets / kTextHeight);
    p.value_width = kTextLeft + value * kTextHeight;
    float lit = h.scale * h.lit;
    float name_end = (kTextLeft + name * kTextHeight) * lit;
    float value_end = p.value_width * lit;
    float room = ScreenRight() - kEdgeGap - kTickGap - h.left - h.name_x;
    float fit = std::min({1.0f, room / (h.value_x + value_end), (room - kNameGap) / (name_end + value_end)});
    p.scale = h.scale * fit;
    p.value_x = h.name_x + std::max(h.value_x * fit, name_end * fit + kNameGap);
}

// how far right of the names the bar ends, the label clips scaled by lit
float Reach(const Page& p, float lit) {
    return p.value_x - p.host->name_x + p.value_width * p.scale * lit + kTickGap;
}

// the bar on the focused row reaches right, past the values, its ends and line as stock
void StretchBar(X86Context& ctx, const Page& p, uint32_t root, float right) {
    const Bar& stock = p.host->bar;
    uint32_t bar = Member(ctx, Member(ctx, root, "Main"), "ButtonSelector");
    if (flash::Type(bar) != flash::kSprite) return;
    uint32_t data = R32(bar + flash::kClipData);
    if (!data || data == flash::kNoData || R32(data + flash::kDataFrame) != kBarRest) return;
    float stretch = (right - kBarLeft) / (stock.tick - kBarLeft);
    int left = 256;
    for (uint32_t part = flash::FirstChild(bar); part && left; part = R32(part + flash::kClipNext), left--) {
        int depth = flash::Depth(part);
        if (depth == kBarBox) G<float>(part + flash::kClipScaleX) = stock.box * stretch;
        if (depth == kBarLine) G<float>(part + flash::kClipX) = stock.line + right - stock.tick;
        if (depth == kBarTick) G<float>(part + flash::kClipX) = right;
        if (depth == kBarScan) {
            G<float>(part + flash::kClipScaleX) = stretch;
            G<float>(part + flash::kClipX) = kBarLeft + (stock.scan - kBarLeft) * stretch;
        }
    }
}

// the stock row a flash of TextAnim is on; the second row's are four
size_t FlashRow(int depth) {
    if (depth == kFlashFirst) return 0;
    if (depth == kFlashLast) return 3;
    return depth == 19 ? 2 : 1;
}

// a flash for each row past the stock ones, as it shows
void AddFlashes(X86Context& ctx, uint32_t holder) {
    Page& p = g_page;
    int frame = flash::Frame(holder);
    size_t count = p.mode ? p.slots : size_t(kStockRows + kEntries);
    for (size_t row = kStockRows; row < count; row++) {
        int late = frame - FlashFrame(row);
        size_t i = row - kStockRows;
        if (late < 0 || late >= effects::kFlashWindow || p.flash[i]) continue;
        char name[16];
        std::snprintf(name, sizeof(name), "RC_F%d", int(i));
        uint32_t clip = p.mode ? p.name[row] : p.entry[i];
        float y = G<float>(clip + flash::kClipY) - kFlashRise;
        p.flash[i] = effects::CopyFlash(ctx, holder, flash::ChildAt(holder, kFlashLast), name, kFlashDepth + int(i), y);
    }
}

// the lines around the buttons end under the last one, and go as far past the stock bar as the bar does
void SetLines(const Page& p) {
    effects::Path path;
    path.page = p.host->page;
    uint32_t last = p.mode ? p.name[p.slots - 1] : p.entry[kEntries - 1];
    path.bottom = G<float>(last + flash::kClipY) + effects::kLinesDrop;
    path.mirrored = p.mode != 0;
    if (p.mode) {
        float room = ScreenRight() - kEdgeGap - kHolderX - kLinesRight;
        path.wider = std::max(0.0f, std::min(Reach(p, p.host->lit) - p.host->bar.tick, room));
    }
    effects::SetPath(path);
}

// the flashes reach as far past the stock bar as the bar does, their left ends kept; none past the last row
void StretchFlashes(const Page& p, uint32_t holder, float right) {
    float scale = 1.0f + (right - p.host->bar.tick) / kFlashWidth;
    int left = 256;
    for (uint32_t part = flash::FirstChild(holder); part && left; part = R32(part + flash::kClipNext), left--) {
        int depth = flash::Depth(part);
        bool stock = depth >= kFlashFirst && depth <= kFlashLast;
        bool ours = std::find(std::begin(p.flash), std::end(p.flash), part) != std::end(p.flash);
        if (!stock && !ours) continue;
        if (stock && FlashRow(depth) >= p.slots) Hide(part);
        float& x = G<float>(part + flash::kClipX);
        float& now = G<float>(part + flash::kClipScaleX);
        x += (now - scale) * kFlashLeft;
        now = scale;
    }
}

// Delete on a binding row
void Clear(X86Context& ctx, const Row* row) {
    if (!row || row->kind != app::rows::Kind::Bind) return;
    std::string was = app::rows::Value(*row);
    input::Unbind(size_t(row->id));
    if (app::rows::Value(*row) != was) Sound(ctx);
}

const Host* FindHost(const char* name) {
    for (const Host& h : kHosts)
        if (std::strcmp(name, h.page) == 0) return &h;
    return nullptr;
}

// the page's clips made again: the stock buttons and ours, or the rows of the mode asked for
void Build(X86Context& ctx, const Host& host, uint32_t root, uint32_t holder, uint32_t menu) {
    Page& p = g_page;
    p = {};
    for (Field& f : g_fields) f.data = 0;
    p.host = &host;
    p.mode = g_next;
    g_next = 0;
    // back from a category is its list
    const Row* back = nullptr;
    if (!p.mode && Grouped(g_last) && g_group) {
        back = g_group;
        g_group = nullptr;
        p.mode = g_last;
    }
    p.failed = !(p.mode ? Rows(ctx, root, holder, menu) : Entries(ctx, root, holder));
    const char* shown = p.mode ? kCaptions[p.mode - 1] : "buttons";
    LOGI("options menu: %s, %s%s", host.page, shown, p.failed ? ", failed" : "");
    if (!p.failed && !p.mode && g_last) Focus(ctx, p.entry[g_last - 1]);
    size_t at = size_t(std::find(p.rows.begin(), p.rows.end(), back) - p.rows.begin());
    if (!p.failed && back && at < p.slots) Focus(ctx, p.name[at]);
    g_last = p.mode;
}

// the key binding's next step, see Page::capture
void UpdateCapture(uint32_t ui, uint32_t id) {
    Page& p = g_page;
    int vk = input::PressedKey();
    if (p.capture == 2 && vk) {
        if (vk != kEscape) input::Bind(size_t(p.rows[p.bind]->id), vk);
        p.capture = 3;
    } else if (p.capture != 2 && !vk) {
        p.capture = p.capture == 1 ? 2 : 0;
    } else if (id == kInputBack) {
        p.capture = 0;  // a controller's back
    }
    W32(ui + kMenuInput, 0);
}

// past either end the rows scroll, then go round; false off the ends
bool UpdateScroll(X86Context& ctx, size_t slot, uint32_t id) {
    Page& p = g_page;
    size_t hidden = p.rows.size() - p.slots;
    if (id == kInputUp && slot == 0) {
        if (p.top) {
            p.top--;
        } else {
            p.top = hidden;
            Focus(ctx, p.name[p.slots - 1]);
        }
        return true;
    }
    if (id == kInputDown && slot == p.slots - 1) {
        if (p.top < hidden) {
            p.top++;
        } else {
            p.top = 0;
            Focus(ctx, p.name[0]);
        }
        return true;
    }
    return false;
}

// left, right or confirm on a row: a value steps, a binding listens, the last restores
void ApplyRowInput(size_t slot, uint32_t id, bool locked) {
    Page& p = g_page;
    const Row* row = p.rows[p.top + slot];
    bool value = row && row->kind == app::rows::Kind::Value;
    bool changes = id >= kInputLeft && id <= kInputConfirm;
    if (value && changes) {
        if (!locked) app::rows::Value(*row, id == kInputLeft ? -1 : 1);
    } else if (id == kInputConfirm && row && row->kind == app::rows::Kind::Heading) {
        g_group = row;
        g_next = p.mode;
    } else if (id == kInputConfirm && row) {
        p.capture = 1;
        p.bind = p.top + slot;
    } else if (id == kInputConfirm) {
        app::rows::Defaults(p.mode - 1);
    }
}

// a slider stops at its ends, where the other values go round
bool SliderStops(const Page& p, size_t slot, uint32_t id) {
    if (int(slot) != p.slider) return false;
    float full = app::rows::Slider(*p.rows[slot]);
    return id == kInputConfirm || (id == kInputLeft && full <= 0) || (id == kInputRight && full >= 1);
}

void UpdateRow(X86Context& ctx, uint32_t ui, size_t slot, uint32_t id, bool clear) {
    const Row* row = g_page.rows[g_page.top + slot];
    if (clear) Clear(ctx, row);
    bool value = row && row->kind == app::rows::Kind::Value;
    bool locked = row && (!app::rows::Enabled(*row) || SliderStops(g_page, slot, id));  // or greyed in the panel
    bool edge = UpdateScroll(ctx, slot, id);
    if (edge) {
        W32(ui + kMenuInput, 0);
    } else {
        ApplyRowInput(slot, id, locked);
    }
    bool stepped = value && !locked && (id == kInputLeft || id == kInputRight);
    if (edge || stepped) Sound(ctx);
}

// the title, the rows' names and values
void UpdateTexts(const Page& p) {
    // a value lights up with its name: a clip's matrix, then its colours
    constexpr uint32_t kMatrixAndColours = 0x38;
    Write(g_fields[kTitle], app::Ui(g_group ? g_group->label : kCaptions[p.mode - 1]));
    for (size_t i = 0; i < p.slots; i++) {
        const Row* row = p.rows[p.top + i];
        Write(g_fields[kName + i], NameText(row));
        if (int(i) == p.slider) continue;
        Write(g_fields[kValue + i], ValueText(p, p.top + i));
        uint32_t from = flash::FirstChild(p.name[i]);
        uint32_t to = flash::FirstChild(p.value[i]);
        if (!from || !to) continue;
        std::memcpy(HostPtr(to + flash::kClipMatrix), HostPtr(from + flash::kClipMatrix), kMatrixAndColours);
    }
}

void Tick(X86Context& ctx, uint32_t ui) {
    // read every tick, so a Delete that answers a capture is not a fresh press once it ends
    bool clear = input::TakeDeletePress();
    Page& p = g_page;
    const char* name = static_cast<const char*>(HostPtr(ui + kPageName));
    const Host* host = FindHost(name);
    bool running = host && R32(flash::kPlayerReady) == 1 && R32(flash::kPlayer) && R32(ui + kPageReady) == kPageRunning;
    if (!running) {
        if (*name && !host) {
            g_next = g_last = 0;
            g_group = nullptr;
        }
        p = {};
        return;
    }
    uint32_t going = R32(ui + kPageLeaving);
    bool leaving = going || R32(ui + kPageAsked) == 1;
    uint32_t root = flash::Level(flash::kMenuLevel);
    uint32_t holder = Member(ctx, root, "Main");
    uint32_t menu = Member(ctx, root, "MyMenu");
    if (host->holder) holder = Member(ctx, holder, host->holder);
    if (!holder || !menu) return;
    if (p.failed) {
        if (going == 1) p = {};
        return;
    }
    if (p.mode < 0 || Member(ctx, holder, p.mode ? "RC_N0" : "RC_E0") != p.first) {
        if (!leaving) Build(ctx, *host, root, holder, menu);
        return;
    }
    if (p.mode) UpdateLayout(ctx, p);
    Follow(p);
    if (host->flashes) {
        AddFlashes(ctx, holder);
        SetLines(p);
    }
    if (going == 1) p = {};
    if (leaving) return;
    uint32_t id = InputTaken(ui) ? R32(ui + kMenuInput) : 0;
    uint32_t focus = Member(ctx, menu, "mFocusButton");
    if (!p.mode) {
        const uint32_t* at = std::find(std::begin(p.entry), std::end(p.entry), focus);
        if (id == kInputConfirm && at != std::end(p.entry)) {
            g_next = int(at - p.entry) + 1;
            g_group = nullptr;
        }
        return;
    }
    size_t slot = size_t(std::find(p.name, p.name + p.slots, focus) - p.name);
    if (p.capture) {
        UpdateCapture(ui, id);
    } else if (slot < p.slots) {
        UpdateRow(ctx, ui, slot, id, clear);
    }
    UpdateTexts(p);
    UpdateSlider(ctx, p);
    if (slot >= p.slots) return;
    uint32_t label = flash::FirstChild(focus);
    float right = std::max(p.host->bar.tick, Reach(p, label ? G<float>(label + flash::kClipScaleX) : 1.0f));
    StretchBar(ctx, p, root, right);
    if (p.host->flashes) StretchFlashes(p, holder, right);
}

}  // namespace

// ebp the front end, after the cursor's input and before the Flash player runs the page's script
void OptionsMenu(X86Context& ctx, uint8_t*) {
    X86Context saved = ctx;
    Tick(ctx, ctx.ebp);
    ctx = saved;
}

namespace game {

// mouse.cpp: a key binding takes the next click
bool OptionsCapturing() { return g_page.capture != 0; }

// prompts.cpp's string lookup: a text of the page by its string id, 0 for none
uint32_t OptionsText(uint32_t id) {
    for (const Field& f : g_fields)
        if (f.text && f.id == id) return f.text;
    return 0;
}

}  // namespace game
