#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// the F10 settings panel: the SDK's with Black's pages, drawn by DrawUi (GameInfo::ui)
namespace app {

void InitMenu();  // before the window
bool MenuOpen();
bool Capturing();  // a key binding waits for a key
void ToggleTextureReplacement();  // the bind's: flips and saves the setting
void DrawUi(double fps);
// the game menus' cursor (HCURSOR): cursor.png beside the exe sized to the frame, else the system arrow
void* CursorImage();

// the panel's rows, for the game's own options menu
namespace rows {

enum class Kind { Heading, Value, Bind };
struct Row {
    Kind kind;
    int id;  // a bind row's input action
    const char* label;
};
const Row* Page(int page, size_t* count);         // 0 the settings, 1 mouse and keyboard, 2 controller
std::string Value(const Row& row, int step = 0);  // what the row shows, stepped first when step is not zero
void Defaults(int page);
// false for a row shown greyed that takes no change: HDR output without an HDR display
bool Enabled(const Row& row);
// how full the row's slider is, 0 to 1; negative for a row without one
float Slider(const Row& row);

}  // namespace rows

}  // namespace app
