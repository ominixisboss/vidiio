// Drawing primitives for the Switch UI: SDL2 renderer + SDL2_ttf text.
// Owned by the UI agent; used by app.cpp.
#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <string>
#include <vector>

namespace colors {
const SDL_Color bg      = {11, 13, 18, 255};
const SDL_Color panel   = {22, 25, 34, 255};
const SDL_Color panelHi = {36, 42, 60, 255};
const SDL_Color accent  = {229, 9, 20, 255};
const SDL_Color text    = {240, 242, 248, 255};
const SDL_Color textDim = {150, 158, 175, 255};
const SDL_Color good    = {52, 199, 89, 255};
const SDL_Color warn    = {255, 190, 60, 255};
const SDL_Color bad     = {255, 80, 80, 255};
}  // namespace colors

class Ui {
public:
    // TTF_Init and load the font: "romfs:/font.ttf", then "sdmc:/switch/vidiio/font.ttf".
    bool init(SDL_Renderer* renderer);
    void shutdown();

    void clear();  // fill the screen with colors::bg

    void rect(int x, int y, int w, int h, SDL_Color c, bool filled = true);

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
