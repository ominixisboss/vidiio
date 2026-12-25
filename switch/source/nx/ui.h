// Drawing primitives for the Switch UI: SDL2 renderer + SDL2_ttf text.
// Owned by the UI agent; used by app.cpp.
#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <string>
#include <vector>

// Colours follow the Android app theme: near-black background, dark surfaces, Vidiio red.
namespace colors {
const SDL_Color bg      = {8, 8, 8, 255};
const SDL_Color panel   = {18, 18, 18, 255};
const SDL_Color panelHi = {32, 32, 34, 255};
const SDL_Color accent  = {229, 9, 20, 255};
const SDL_Color text    = {240, 242, 248, 255};
const SDL_Color textDim = {163, 163, 163, 255};
const SDL_Color good    = {76, 175, 80, 255};
const SDL_Color warn    = {255, 152, 0, 255};
const SDL_Color bad     = {244, 67, 54, 255};
}  // namespace colors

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
