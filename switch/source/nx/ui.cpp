// Drawing primitives for the Switch UI: SDL2 renderer + SDL2_ttf text.
#include "ui.h"

#include "core/theme.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

bool g_ttfInit = false;

// True when a file can be opened for reading (romfs: and sdmc: are libnx paths).
bool fileExists(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool isContinuationByte(unsigned char c) { return (c & 0xC0) == 0x80; }

SDL_Color toSdl(const ThemeRgb& c) {
    return SDL_Color{c.r, c.g, c.b, 255};
}

// Mix two colours: weight is how much of a goes into the result (0..1).
SDL_Color mix(SDL_Color a, SDL_Color b, double weight) {
    auto ch = [weight](int x, int y) {
        const double v = static_cast<double>(x) * weight + static_cast<double>(y) * (1.0 - weight);
        return static_cast<Uint8>(v < 0.0 ? 0.0 : (v > 255.0 ? 255.0 : v + 0.5));
    };
    return SDL_Color{ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), 255};
}

// Labels drawn on screen stay cached: a label is rendered once and reused until it is
// pushed out of the cache, so menus do not rebuild every glyph on every frame.
constexpr size_t kMaxTextCache = 512;  // SDL textures kept for labels

std::string textCacheKey(const std::string& s, int size, bool bold, SDL_Color c) {
    std::string key;
    key.reserve(s.size() + 24);
    key += s;
    key.push_back('\x1f');
    key += std::to_string(size);
    key.push_back(bold ? 'b' : 'r');
    key.push_back(static_cast<char>(c.r));
    key.push_back(static_cast<char>(c.g));
    key.push_back(static_cast<char>(c.b));
    key.push_back(static_cast<char>(c.a));
    return key;
}

}  // namespace

SDL_Color blendColor(SDL_Color a, SDL_Color b, float weight) {
    if (weight < 0.0f) weight = 0.0f;
    if (weight > 1.0f) weight = 1.0f;
    auto ch = [weight](int x, int y) {
        const float v = static_cast<float>(x) * weight + static_cast<float>(y) * (1.0f - weight);
        return static_cast<Uint8>(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v + 0.5f));
    };
    return SDL_Color{ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
}

void applyTheme(int index) {
    const Theme& t = themeAt(index);
    colors::bg = toSdl(t.bg);
    colors::panel = toSdl(t.panel);
    colors::menu = toSdl(t.menu);
    colors::panelHi = toSdl(t.panelHi);
    colors::row = toSdl(t.row);
    colors::nav = toSdl(t.nav);
    colors::line = toSdl(t.line);
    colors::accent = toSdl(t.accent);
    colors::accent2 = toSdl(t.accent2);
    colors::onAccent = toSdl(t.onAccent);
    // A dark accent tint (about a quarter accent, three quarters background) for active
    // chips, toggle tracks and icon circles, plus a translucent accent for glows.
    colors::accentSoft = mix(colors::accent, colors::bg, 0.26);
    colors::accentFaint = withAlpha(colors::accent, 70);
}

SDL_Color withAlpha(SDL_Color c, int alpha) {
    c.a = static_cast<Uint8>(alpha < 0 ? 0 : (alpha > 255 ? 255 : alpha));
    return c;
}

bool Ui::init(SDL_Renderer* renderer) {
    renderer_ = renderer;
    if (!renderer_) return false;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    if (!g_ttfInit) {
        if (TTF_Init() != 0) return false;
        g_ttfInit = true;
    }

    const char* candidates[] = {"romfs:/font.ttf", "sdmc:/switch/vidiio/font.ttf"};
    for (const char* path : candidates) {
        if (!fileExists(path)) continue;
        fontPath_ = path;
        // Warm the default size so init() fails early if the font is unusable.
        if (font(22, false) != nullptr) return true;
        fontPath_.clear();
    }
    return false;
}

void Ui::shutdown() {
    for (auto& entry : textCache_) {
        if (entry.second.texture) SDL_DestroyTexture(entry.second.texture);
    }
    textCache_.clear();
    textLru_.clear();
    for (auto& entry : fonts_) {
        if (entry.font) {
            TTF_CloseFont(entry.font);
            entry.font = nullptr;
        }
    }
    fonts_.clear();
    fontPath_.clear();
    renderer_ = nullptr;
    if (g_ttfInit) {
        TTF_Quit();
        g_ttfInit = false;
    }
}

TTF_Font* Ui::font(int size, bool bold) {
    if (fontPath_.empty()) return nullptr;
    if (size <= 0) size = 22;
    for (auto& entry : fonts_) {
        if (entry.size == size && entry.bold == bold) return entry.font;
    }
    TTF_Font* f = TTF_OpenFont(fontPath_.c_str(), size);
    if (!f) return nullptr;
    // A separate instance per style so the bold style never bleeds into regular text.
    if (bold) TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    fonts_.push_back(FontEntry{size, bold, f});
    return f;
}

void Ui::clear() {
    if (!renderer_) return;
    SDL_SetRenderDrawColor(renderer_, colors::bg.r, colors::bg.g, colors::bg.b, colors::bg.a);
    SDL_RenderClear(renderer_);
}

void Ui::rect(int x, int y, int w, int h, SDL_Color c, bool filled) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_Rect r{x, y, w, h};
    if (filled) {
        SDL_RenderFillRect(renderer_, &r);
    } else {
        SDL_RenderDrawRect(renderer_, &r);
    }
}

void Ui::roundRect(int x, int y, int w, int h, int r, SDL_Color c) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    if (r <= 0) {
        rect(x, y, w, h, c);
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = 0; dy < h; ++dy) {
        int inset = 0;
        const int edge = dy < h - 1 - dy ? dy : h - 1 - dy;
        if (edge < r) {
            const double d = static_cast<double>(r - edge) - 0.5;
            const double v = static_cast<double>(r) * static_cast<double>(r) - d * d;
            const int cut = r - static_cast<int>(std::sqrt(v > 0.0 ? v : 0.0));
            inset = cut > 0 ? cut : 0;
        }
        SDL_Rect row{x + inset, y + dy, w - 2 * inset, 1};
        if (row.w > 0) SDL_RenderFillRect(renderer_, &row);
    }
}

void Ui::circle(int cx, int cy, int r, SDL_Color c) {
    if (!renderer_ || r <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = -r; dy <= r; ++dy) {
        const double v = static_cast<double>(r) * static_cast<double>(r) - static_cast<double>(dy) * dy;
        const int dx = static_cast<int>(std::sqrt(v > 0.0 ? v : 0.0));
        SDL_Rect row{cx - dx, cy + dy, 2 * dx + 1, 1};
        SDL_RenderFillRect(renderer_, &row);
    }
}

void Ui::triangle(int cx, int topY, int baseW, int height, SDL_Color c) {
    if (!renderer_ || baseW <= 0 || height <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int i = 0; i < height; ++i) {
        const int half = static_cast<int>((static_cast<long long>(baseW) * (i + 1)) / (2LL * height));
        SDL_Rect row{cx - half, topY + i, 2 * half + 1, 1};
        SDL_RenderFillRect(renderer_, &row);
    }
}

void Ui::line(int x1, int y1, int x2, int y2, int thickness, SDL_Color c) {
    if (!renderer_) return;
    if (thickness < 1) thickness = 1;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    const int half = thickness / 2;
    for (int dx = -half; dx <= half; ++dx) {
        for (int dy = -half; dy <= half; ++dy) {
            SDL_RenderDrawLine(renderer_, x1 + dx, y1 + dy, x2 + dx, y2 + dy);
        }
    }
}

void Ui::gradient(int x, int y, int w, int h, SDL_Color from, SDL_Color to, bool horizontal) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    const int span = horizontal ? w : h;
    int bands = span < 64 ? span : 64;
    if (bands < 1) bands = 1;
    for (int i = 0; i < bands; ++i) {
        const int s0 = (span * i) / bands;
        const int s1 = (span * (i + 1)) / bands;
        if (s1 <= s0) continue;
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(bands);
        const SDL_Color c = blendColor(from, to, 1.0f - t);
        if (horizontal) rect(x + s0, y, s1 - s0, h, c);
        else rect(x, y + s0, w, s1 - s0, c);
    }
}

void Ui::gradientRoundRect(int x, int y, int w, int h, int r, SDL_Color from, SDL_Color to,
                           bool horizontal) {
    if (!renderer_ || w <= 0 || h <= 0) return;
    if (r <= 0) {
        gradient(x, y, w, h, from, to, horizontal);
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int dy = 0; dy < h; ++dy) {
        int inset = 0;
        const int edge = dy < h - 1 - dy ? dy : h - 1 - dy;
        if (edge < r) {
            const double d = static_cast<double>(r - edge) - 0.5;
            const double v = static_cast<double>(r) * static_cast<double>(r) - d * d;
            const int cut = r - static_cast<int>(std::sqrt(v > 0.0 ? v : 0.0));
            inset = cut > 0 ? cut : 0;
        }
        const int rw = w - 2 * inset;
        if (rw <= 0) continue;
        if (!horizontal) {
            // One fill per row: the colour changes only with the height.
            const float t = h > 1 ? static_cast<float>(dy) / static_cast<float>(h - 1) : 0.0f;
            rect(x + inset, y + dy, rw, 1, blendColor(from, to, 1.0f - t));
            continue;
        }
        int bands = w < 48 ? w : 48;
        if (bands < 1) bands = 1;
        for (int i = 0; i < bands; ++i) {
            const int s0 = (rw * i) / bands;
            const int s1 = (rw * (i + 1)) / bands;
            if (s1 <= s0) continue;
            // The gradient is spread across the full width of the shape.
            const float mid = static_cast<float>(inset + s0 + (s1 - s0) / 2);
            const float t = w > 1 ? mid / static_cast<float>(w) : 0.0f;
            rect(x + inset + s0, y + dy, s1 - s0, 1, blendColor(from, to, 1.0f - t));
        }
    }
}

int Ui::text(const std::string& s, int x, int y, SDL_Color c, int size, bool bold) {
    if (!renderer_ || s.empty()) return 0;

    const std::string key = textCacheKey(s, size, bold, c);
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
    auto hit = textCache_.find(key);
    if (hit != textCache_.end()) {
        // Cached label: draw it again and mark it as the most recently used one.
        textLru_.splice(textLru_.begin(), textLru_, hit->second.lru);
        tex = hit->second.texture;
        w = hit->second.width;
        h = hit->second.height;
    } else {
        TTF_Font* f = font(size, bold);
        if (!f) return 0;
        SDL_Surface* surface = TTF_RenderUTF8_Blended(f, s.c_str(), c);
        if (!surface) return 0;
        w = surface->w;
        h = surface->h;
        tex = SDL_CreateTextureFromSurface(renderer_, surface);
        SDL_FreeSurface(surface);
        if (!tex) return 0;
        if (c.a < 255) SDL_SetTextureAlphaMod(tex, c.a);
        // Drop the least recently used labels when the cache is full.
        while (textCache_.size() >= kMaxTextCache && !textLru_.empty()) {
            auto old = textCache_.find(textLru_.back());
            if (old != textCache_.end()) {
                if (old->second.texture) SDL_DestroyTexture(old->second.texture);
                textCache_.erase(old);
            }
            textLru_.pop_back();
        }
        textLru_.push_front(key);
        TextTexture entry;
        entry.texture = tex;
        entry.width = w;
        entry.height = h;
        entry.lru = textLru_.begin();
        textCache_.emplace(key, entry);
    }

    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(renderer_, tex, nullptr, &dst);
    return w;
}

int Ui::textWidth(const std::string& s, int size, bool bold) {
    if (s.empty()) return 0;
    TTF_Font* f = font(size, bold);
    if (!f) return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(f, s.c_str(), &w, &h) != 0) return 0;
    return w;
}

void Ui::textRight(const std::string& s, int rightX, int y, SDL_Color c, int size, bool bold) {
    const int w = textWidth(s, size, bold);
    text(s, rightX - w, y, c, size, bold);
}

void Ui::textCenter(const std::string& s, int centerX, int y, SDL_Color c, int size, bool bold) {
    const int w = textWidth(s, size, bold);
    text(s, centerX - w / 2, y, c, size, bold);
}

std::vector<std::string> Ui::wrap(const std::string& s, int maxWidth, int size, bool bold) {
    std::vector<std::string> lines;
    if (s.empty()) return lines;

    // Split on explicit newlines first so blank lines and paragraph breaks survive.
    size_t start = 0;
    while (true) {
        size_t nl = s.find('\n', start);
        std::string para = (nl == std::string::npos) ? s.substr(start) : s.substr(start, nl - start);
        if (!para.empty() && para.back() == '\r') para.pop_back();

        if (maxWidth <= 0) {
            lines.push_back(para);
        } else if (para.empty()) {
            lines.push_back("");
        } else {
            // Greedy word wrap on spaces.
            std::string current;
            size_t i = 0;
            while (i <= para.size()) {
                size_t sp = para.find(' ', i);
                std::string word = (sp == std::string::npos) ? para.substr(i) : para.substr(i, sp - i);
                i = (sp == std::string::npos) ? para.size() + 1 : sp + 1;

                if (!word.empty()) {
                    std::string candidate = current.empty() ? word : current + " " + word;
                    if (textWidth(candidate, size, bold) <= maxWidth) {
                        current = candidate;
                        continue;
                    }
                    if (!current.empty()) {
                        lines.push_back(current);
                        current.clear();
                    }
                    // A single word wider than the line: break it on code point boundaries.
                    if (textWidth(word, size, bold) > maxWidth) {
                        std::string piece;
                        for (size_t k = 0; k < word.size();) {
                            // Take one whole UTF-8 code point (lead byte plus continuation bytes).
                            size_t next = k + 1;
                            while (next < word.size() &&
                                   isContinuationByte(static_cast<unsigned char>(word[next]))) {
                                ++next;
                            }
                            std::string glyph = word.substr(k, next - k);
                            if (!piece.empty() && textWidth(piece + glyph, size, bold) > maxWidth) {
                                lines.push_back(piece);
                                piece.clear();
                            }
                            piece += glyph;
                            k = next;
                        }
                        current = piece;
                    } else {
                        current = word;
                    }
                }
            }
            if (!current.empty()) lines.push_back(current);
        }

        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

int Ui::paragraph(const std::string& s, int x, int y, int maxWidth, SDL_Color c, int size, int maxLines) {
    if (s.empty() || maxLines <= 0) return 0;
    std::vector<std::string> lines = wrap(s, maxWidth, size, false);
    if (static_cast<int>(lines.size()) > maxLines) lines.resize(static_cast<size_t>(maxLines));

    const int lineHeight = size + 6;
    int curY = y;
    for (const auto& line : lines) {
        if (!line.empty()) text(line, x, curY, c, size, false);
        curY += lineHeight;
    }
    return curY - y;
}
