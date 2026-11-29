#pragma once

#include <SDL2/SDL.h>
#include <string>

// The UI draws all text with a tiny 5x7 bitmap font scaled up by whole pixels, which keeps the
// renderer software-only and avoids shipping a TTF rasterizer.
namespace romm::ui {

constexpr int kGlyphWidth = 5;
constexpr int kGlyphHeight = 7;
constexpr int kDefaultTextScale = 2;

// Horizontal distance from one glyph to the next at a given scale (glyph plus spacing each side).
constexpr int glyphAdvance(int scale) {
    return kGlyphWidth * scale + 2 * scale;
}

// Blank space drawText leaves before the first glyph.
constexpr int textInset(int scale) {
    return 4 * scale;
}

// Replace the built-in glyphs with the HD44780 set from romfs. Returns false (and keeps the
// built-in set) when the file is missing or malformed.
bool loadHd44780Font(const char* path = "romfs:/HD44780_font.txt");

// Draw UTF-8 text with its top-left at (x, y). Accented Latin letters are folded to ASCII and
// anything the font cannot show is drawn as '?'.
void drawText(SDL_Renderer* renderer, int x, int y, const std::string& text, SDL_Color color,
              int scale = kDefaultTextScale);

} // namespace romm::ui
