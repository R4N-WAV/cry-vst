#include "cry_theme.h"
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#endif

namespace Cry {

namespace fs = std::filesystem;
static const char* const kNames[kThemeCount] = {"cobalt", "cerulean", "steel", "ultramarine"};

const char* themeName(int t) { return (t >= 0 && t < kThemeCount) ? kNames[t] : kNames[kCobalt]; }

static fs::path settingsFile() {
    fs::path dir;
#if defined(_WIN32)
    if (const wchar_t* a = _wgetenv(L"APPDATA")) dir = fs::path(a);
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) dir = fs::path(h) / "Library" / "Application Support";
#else
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) dir = fs::path(x);
    else if (const char* h = std::getenv("HOME")) dir = fs::path(h) / ".config";
#endif
    if (dir.empty()) return {};
    return dir / "Cry" / "last_theme.txt";
}

int loadLastTheme() {
    try {
        const fs::path p = settingsFile();
        if (p.empty()) return kCobalt;
        std::ifstream f(p);
        std::string s;
        if (!(f >> s)) return kCobalt;
        for (int t = 0; t < kThemeCount; ++t)
            if (s == kNames[t]) return t;
    } catch (...) {
    }
    return kCobalt;
}

void saveLastTheme(int theme) {
    try {
        const fs::path p = settingsFile();
        if (p.empty()) return;
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        const fs::path tmp = p.string() + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            if (!f) return;
            f << themeName(theme) << "\n";
        }
        fs::rename(tmp, p, ec);   // atomic replace: other instances never read half a file
        if (ec) { fs::remove(p, ec); fs::rename(tmp, p, ec); }
    } catch (...) {
    }
}

int themeForKey(char c) {
    switch (std::toupper(static_cast<unsigned char>(c))) {
    case 'U': return kUltramarine;
    case 'S': return kSteel;
    case 'L': return kCerulean;
    case 'C': return kCobalt;
    default: return -1;
    }
}

int heldThemeKey(char typed) {
#if defined(_WIN32)
    for (char c : {'U', 'S', 'L', 'C'})
        if (GetAsyncKeyState(c) & 0x8000) return themeForKey(c);
#elif defined(__APPLE__)
    // kVK_ANSI_U 0x20, kVK_ANSI_S 0x01, kVK_ANSI_L 0x25, kVK_ANSI_C 0x08
    const struct { CGKeyCode code; char c; } keys[] = {{0x20, 'U'}, {0x01, 'S'}, {0x25, 'L'}, {0x08, 'C'}};
    for (auto& k : keys)
        if (CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, k.code)) return themeForKey(k.c);
#endif
    return typed ? themeForKey(typed) : -1;
}

} // namespace Cry
