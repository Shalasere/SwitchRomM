#pragma once

// Text drawing with the console's own shared fonts (the system UI font, with the Chinese and
// Korean fonts as fallbacks for characters it lacks), rasterised by SDL2_ttf. Glyphs are rendered
// once per size and kept as textures, so a frame only copies them.
//
// Sizes are "scales": scale 2 is body text (about 14 px from baseline to cap height), 3 is the
// burn-in box and large headings, 5 the pairing code. A position is the top of the capitals, as
// with the bitmap font this replaced.

#include <SDL2/SDL.h>

#include <string>
#include <vector>

namespace romm::ui {

constexpr int kDefaultTextScale = 2;

// Load the shared fonts and keep `renderer` for glyph textures. False (with the reason logged)
// if the fonts cannot be loaded; drawing then does nothing and measuring returns 0.
bool openFonts(SDL_Renderer* renderer);
// Free the glyph cache and fonts. Call before the renderer is destroyed.
void closeFonts();

// Draw UTF-8 text with the top of its capitals at `y`. Characters no font has are drawn as '?'.
void drawText(SDL_Renderer* renderer, int x, int y, const std::string& text, SDL_Color color,
              int scale = kDefaultTextScale);

// Width of `text` in pixels.
int textWidth(const std::string& text, int scale = kDefaultTextScale);
// Height from the top of the capitals to the baseline.
int capHeight(int scale = kDefaultTextScale);

// `text` cut to fit `maxWidth` pixels, ending in "..." when shortened. Never splits a character.
std::string fitText(const std::string& text, int maxWidth, int scale = kDefaultTextScale);
// `text` broken into lines no wider than `maxWidth`: at spaces where possible, always at newlines.
// Runs of whitespace become one space, blank lines are dropped, and a word wider than a line is
// split between characters.
std::vector<std::string> wrapText(const std::string& text, int maxWidth, int scale = kDefaultTextScale);

} // namespace romm::ui
