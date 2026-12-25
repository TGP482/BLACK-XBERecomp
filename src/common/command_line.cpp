#include "common/command_line.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdlib>
#include <string_view>

namespace app {

std::filesystem::path GameArgument() {
    constexpr std::wstring_view kName = L"--game";
    for (int i = 1; i < __argc; i++) {
        std::wstring_view arg = __wargv[i];
        if (arg.substr(0, kName.size()) != kName) continue;
        arg.remove_prefix(kName.size());
        if (arg.empty()) return i + 1 < __argc ? __wargv[i + 1] : L"";
        if (arg[0] == L'=') return arg.substr(1);
    }
    return {};
}

bool PrepareOnly() {
    for (int i = 1; i < __argc; i++)
        if (std::wstring_view(__wargv[i]) == L"--prepare") return true;
    return false;
}

void PrintLine(const std::wstring& text) {
    std::wstring line = text + L"\n";
    int size = WideCharToMultiByte(CP_UTF8, 0, line.data(), int(line.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.data(), int(line.size()), utf8.data(), size, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), utf8.data(), DWORD(utf8.size()), &written, nullptr);
}

}  // namespace app
