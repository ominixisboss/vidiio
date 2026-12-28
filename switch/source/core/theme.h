// Colour themes for the Switch UI. The first 10 mirror the Android app's ColorTheme choices
// (Red, Blue, Green, Purple, Orange, Teal, Pink, Indigo, Gold, Mono) with a matching dark
// palette for each one, so the whole layout changes and not only the highlight colour. The
// last 6 (Straw Hat, Grand Line, Gear Five, Sunny, Funimation, HiDive) are Switch-only
// themes offered by the Vidiio Anime NRO.
// Plain data: no SDL, no libnx. Host-testable.
#pragma once

#include <string>

struct ThemeRgb {
    unsigned char r = 0, g = 0, b = 0;
};

struct Theme {
    const char* id;     // "RED" (saved in the settings file)
    const char* name;   // "Red" (shown in Settings)
    ThemeRgb accent;    // highlights, focus rings, active tab, play marks
    ThemeRgb accent2;   // second accent hue: gradients run from accent to accent2
    ThemeRgb onAccent;  // text and icons drawn on an accent fill
    ThemeRgb bg;        // screen background
    ThemeRgb panel;     // panels, keyboard keys, error card
    ThemeRgb menu;      // floating cards, header buttons, toast
    ThemeRgb panelHi;   // selected row, cards
    ThemeRgb row;       // unselected list row, chips
    ThemeRgb nav;       // bottom navigation bar
    ThemeRgb line;      // thin separators and borders
};

// Number of themes in the table (16) and the theme at index. An out-of-range index gives
// the default (Red).
int themeCount();
const Theme& themeAt(int index);

// Number of themes the main Vidiio NRO offers: the original 10. The Switch-only Vidiio
// Anime NRO offers all themeCount() themes, including the 6 extra ones.
int themeStandardCount();

// Index of a theme id (case-insensitive, whitespace ignored); -1 when unknown.
int themeIndexById(const std::string& id);
const char* themeIdAt(int index);

// Theme index saved in a plain text file (one theme id). A missing or unknown id returns
// fallback (Red, index 0, by default).
int loadThemeIndex(const std::string& path, int fallback = 0);

// Write the theme id to <path>.tmp and rename it over <path>. Returns false on failure.
bool saveThemeIndex(const std::string& path, int index);
