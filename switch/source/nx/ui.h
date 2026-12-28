// Drawing primitives for the Switch UI: SDL2 renderer + SDL2_ttf text.
// Owned by the UI agent; used by app.cpp.
#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

// Active theme palette. applyTheme() fills these from the theme table (core/theme.h); every
// screen draws with these values, so a theme change is visible on the next frame.
namespace colors {
inline SDL_Color bg = {8, 8, 8, 255};          // screen background
inline SDL_Color panel = {18, 18, 18, 255};     // panels, keyboard keys, error cards
inline SDL_Color menu = {24, 24, 27, 255};      // floating cards, header buttons, toasts
inline SDL_Color panelHi = {32, 32, 34, 255};   // selected row, cards
inline SDL_Color row = {20, 20, 22, 255};       // unselected list row, chips
inline SDL_Color nav = {12, 12, 13, 255};       // bottom navigation bar
inline SDL_Color line = {32, 32, 34, 255};      // thin separators and borders
inline SDL_Color accent = {229, 9, 20, 255};    // highlights, focus rings, active tab
inline SDL_Color accent2 = {255, 138, 0, 255};  // second accent hue for gradients
inline SDL_Color onAccent = {255, 255, 255, 255};  // text and icons on an accent fill
inline SDL_Color accentSoft = {66, 14, 18, 255};   // dark accent tint for pills and chips
inline SDL_Color accentFaint = {229, 9, 20, 70};   // translucent accent for glows
inline SDL_Color text = {240, 242, 248, 255};
inline SDL_Color textDim = {163, 163, 163, 255};
inline SDL_Color good = {76, 175, 80, 255};
inline SDL_Color warn = {255, 152, 0, 255};
inline SDL_Color bad = {244, 67, 54, 255};
}  // namespace colors

// Copy theme index's palette into colors:: and derive the accent tints. An out-of-range
// index uses the default theme. Safe to call at any time.
void applyTheme(int index);

// 0..255 alpha copy of a colour.
SDL_Color withAlpha(SDL_Color c, int alpha);

// Blend two colours: weight is how much of a is in the result (0 = b, 1 = a). Alpha blends
// too, so a gradient can fade out to transparent.
SDL_Color blendColor(SDL_Color a, SDL_Color b, float weight);

class Ui {
public:
    // TTF_Init and load the font: "romfs:/font.ttf", then "sdmc:/switch/vidiio/font.ttf".
    bool init(SDL_Renderer* renderer);
    void shutdown();

    void clear();  // fill the screen with colors::bg

    void rect(int x, int y, int w, int h, SDL_Color c, bool filled = true);
    // Filled rounded rectangle (radius r pixels).
    void roundRect(int x, int y, int w, int h, int r, SDL_Color c);
    // Filled circle with centre (cx, cy) and radius r.
    void circle(int cx, int cy, int r, SDL_Color c);
    // Filled isosceles triangle pointing up; topY is the tip, baseW the width at topY + height.
    void triangle(int cx, int topY, int baseW, int height, SDL_Color c);
    // Straight line with a simple thickness.
    void line(int x1, int y1, int x2, int y2, int thickness, SDL_Color c);

    // Linear gradient from `from` to `to`, left to right (or top to bottom when horizontal
    // is false). Drawn in a few dozen bands, so it is cheap enough for every frame.
    void gradient(int x, int y, int w, int h, SDL_Color from, SDL_Color to, bool horizontal = true);
    // Rounded rectangle filled with a gradient. Vertical gradients cost one fill per row;
    // horizontal ones spread the gradient across the width in bands.
    void gradientRoundRect(int x, int y, int w, int h, int r, SDL_Color from, SDL_Color to,
                           bool horizontal = true);

    // Draw one line of text. Returns the drawn width in pixels.
    int text(const std::string& s, int x, int y, SDL_Color c, int size = 22, bool bold = false);
    int textWidth(const std::string& s, int size = 22, bool bold = false);
    void textRight(const std::string& s, int rightX, int y, SDL_Color c, int size = 22, bool bold = false);
    void textCenter(const std::string& s, int centerX, int y, SDL_Color c, int size = 22, bool bold = false);

    // Word-wrap text inside maxWidth. Returns the total height drawn.
    int paragraph(const std::string& s, int x, int y, int maxWidth, SDL_Color c, int size = 20, int maxLines = 4);

    // Split text into wrapped lines of at most maxWidth pixels (for measuring/caching).
    std::vector<std::string> wrap(const std::string& s, int maxWidth, int size = 20, bool bold = false);

private:
    // Text cache: each label is turned into a texture once and reused on later frames.
    // Entries are keyed by text, size, weight and colour (alpha included); the least
    // recently used one is destroyed when the cache is full.
    struct TextTexture {
        SDL_Texture* texture = nullptr;
        int width = 0;
        int height = 0;
        std::list<std::string>::iterator lru;
    };
    std::unordered_map<std::string, TextTexture> textCache_;
    std::list<std::string> textLru_;

    SDL_Renderer* renderer_ = nullptr;
    std::string fontPath_;
    struct FontEntry {
        int size;
        bool bold;
        TTF_Font* font;
    };
    std::vector<FontEntry> fonts_;
    TTF_Font* font(int size, bool bold);
};
