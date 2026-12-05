// Cry - colour themes and the secret theme switch.
//
// Each instance keeps its own theme (controller state, saved with the project). The theme changed last,
// in any instance, is written to a small per-user settings file and becomes the theme of the next new
// instance. Default: Cobalt.
#pragma once

namespace Cry {

enum Theme : int { kCobalt = 0, kCerulean = 1, kSteel = 2, kUltramarine = 3, kThemeCount = 4 };

const char* themeName(int theme);          // "cobalt", ...
int loadLastTheme();                       // the last changed theme, or kCobalt
void saveLastTheme(int theme);             // best effort, never throws

// Theme whose letter key is held right now (U Ultramarine, S Steel, L Cerulean, C Cobalt), or -1.
// Asks the OS for the physical key state (Windows, macOS); `typed` holds the key the editor saw go down
// and not yet up, for platforms (Linux) and hosts where the OS query is unavailable.
int heldThemeKey(char typed);
int themeForKey(char c);

} // namespace Cry
