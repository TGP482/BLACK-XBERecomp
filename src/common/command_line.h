#pragma once
#include <filesystem>
#include <string>

// what a launcher passes: --game <path> (or --game=<path>), the disc image or folder to use in place of assets, and
// --prepare, which builds the game's code without a window, prints its progress and ends
namespace app {

std::filesystem::path GameArgument();  // empty without
bool PrepareOnly();
void PrintLine(const std::wstring& text);  // UTF-8, to the output the launcher reads

}  // namespace app
