#include "romm/ui/font.hpp"

#include "romm/logger.hpp"
#include "romm/text.hpp"

#include <SDL2/SDL_ttf.h>
#include <switch.h>

#include <array>
#include <cctype>
#include <cstdint>
#include <unordered_map>
#include <utility>

namespace romm::ui {

namespace {

// Point size per scale step: scale 2 (20 pt) puts capitals about 14 px tall, like the old
// 5x7 bitmap font drawn at twice its size.
constexpr int kPointsPerScale = 10;
constexpr uint32_t kReplacement = '?';
constexpr const char* kEllipsis = "...";

// Tried in this order for each character: the system UI font (Latin, Japanese), then Chinese and
// Korean, then the Nintendo symbols.
constexpr std::array<PlSharedFontType, 6> kFontOrder{PlSharedFontType_Standard,
                                                     PlSharedFontType_ChineseSimplified,
                                                     PlSharedFontType_ExtChineseSimplified,
                                                     PlSharedFontType_ChineseTraditional,
                                                     PlSharedFontType_KO,
                                                     PlSharedFontType_NintendoExt};

struct Glyph {
    uint32_t drawn{kReplacement}; // the character actually drawn: itself, or '?' when no font has it
    int fontIndex{-1};            // which of kFontOrder draws it; -1 if not even '?' can be drawn
    int advance{0};
    SDL_Texture* texture{nullptr}; // rendered on first draw
    int width{0};
    int height{0};
};

// Faces at one size, opened when a character first needs them, and that size's glyphs.
struct SizedFonts {
    std::array<TTF_Font*, kFontOrder.size()> faces{};
    std::array<bool, kFontOrder.size()> tried{};
    std::unordered_map<uint32_t, Glyph> glyphs;
    int ascent{0};
    int capHeight{0};
};

struct FontState {
    SDL_Renderer* renderer{nullptr};
    bool plOpen{false};
    bool ttfOpen{false};
    std::array<PlFontData, kFontOrder.size()> data{};
    std::array<bool, kFontOrder.size()> available{};
    std::unordered_map<int, SizedFonts> sizes;
};

FontState g; // the UI thread is the only user

TTF_Font* face(SizedFonts& sized, size_t index, int scale) {
    if (!sized.tried[index]) {
        sized.tried[index] = true;
        if (g.available[index]) {
            SDL_RWops* rw = SDL_RWFromConstMem(g.data[index].address, static_cast<int>(g.data[index].size));
            sized.faces[index] = rw ? TTF_OpenFontRW(rw, 1, kPointsPerScale * scale) : nullptr;
            if (!sized.faces[index]) {
                logWarn(std::string("Shared font ") + std::to_string(index) + " failed to open: " + TTF_GetError());
            }
        }
    }
    return sized.faces[index];
}

SizedFonts& fontsFor(int scale) {
    auto [it, inserted] = g.sizes.try_emplace(scale);
    SizedFonts& sized = it->second;
    if (inserted) {
        if (TTF_Font* standard = face(sized, 0, scale)) {
            sized.ascent = TTF_FontAscent(standard);
            int minx = 0, maxx = 0, miny = 0, maxy = 0, advance = 0;
            sized.capHeight =
                TTF_GlyphMetrics32(standard, 'H', &minx, &maxx, &miny, &maxy, &advance) == 0 ? maxy : sized.ascent;
        }
    }
    return sized;
}

// The glyph for `cp` at this size, from the first font that has it ('?' if none does).
Glyph& glyphFor(SizedFonts& sized, uint32_t cp, int scale) {
    auto it = sized.glyphs.find(cp);
    if (it != sized.glyphs.end()) {
        return it->second;
    }
    Glyph glyph;
    for (uint32_t candidate : {cp, kReplacement}) {
        for (size_t i = 0; i < kFontOrder.size() && glyph.fontIndex < 0; ++i) {
            TTF_Font* font = face(sized, i, scale);
            if (font && TTF_GlyphIsProvided32(font, candidate)) {
                int minx = 0, maxx = 0, miny = 0, maxy = 0;
                TTF_GlyphMetrics32(font, candidate, &minx, &maxx, &miny, &maxy, &glyph.advance);
                glyph.fontIndex = static_cast<int>(i);
                glyph.drawn = candidate;
            }
        }
        if (glyph.fontIndex >= 0) {
            break;
        }
    }
    return sized.glyphs.emplace(cp, glyph).first->second;
}

// Code points of `text` with the byte offset where each starts. Combining marks are dropped:
// drawn on their own they would land beside the letter rather than on it.
std::vector<std::pair<uint32_t, size_t>> codepoints(const std::string& text) {
    std::vector<std::pair<uint32_t, size_t>> out;
    out.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t start = pos;
        uint32_t cp = 0;
        if (!decodeUtf8(text, pos, cp)) {
            break;
        }
        if (!isCombiningMark(cp)) {
            out.emplace_back(cp, start);
        }
    }
    return out;
}

int advanceOf(uint32_t cp, int scale) {
    if (!g.ttfOpen) {
        return 0;
    }
    SizedFonts& sized = fontsFor(scale);
    return glyphFor(sized, cp, scale).advance;
}

} // namespace

bool openFonts(SDL_Renderer* renderer) {
    g.renderer = renderer;
    Result rc = plInitialize(PlServiceType_User);
    if (R_FAILED(rc)) {
        logLine("Shared font service unavailable (pl:u rc=" + std::to_string(rc) + "); text will not draw.");
        return false;
    }
    g.plOpen = true;
    for (size_t i = 0; i < kFontOrder.size(); ++i) {
        g.available[i] = R_SUCCEEDED(plGetSharedFontByType(&g.data[i], kFontOrder[i])) && g.data[i].address;
    }
    if (!g.available[0]) {
        logError("The system's standard font could not be loaded; text will not draw.");
        return false;
    }
    if (TTF_Init() != 0) {
        logError(std::string("TTF_Init failed: ") + TTF_GetError());
        return false;
    }
    g.ttfOpen = true;
    logLine("Loaded the system's shared fonts.");
    return true;
}

void closeFonts() {
    for (auto& [scale, sized] : g.sizes) {
        for (auto& [cp, glyph] : sized.glyphs) {
            if (glyph.texture) {
                SDL_DestroyTexture(glyph.texture);
            }
        }
        for (TTF_Font* font : sized.faces) {
            if (font) {
                TTF_CloseFont(font);
            }
        }
    }
    g.sizes.clear();
    if (g.ttfOpen) {
        TTF_Quit();
    }
    if (g.plOpen) {
        plExit();
    }
    g = FontState{};
}

void drawText(SDL_Renderer* renderer, int x, int y, const std::string& text, SDL_Color color, int scale) {
    if (!g.ttfOpen || text.empty()) {
        return;
    }
    SizedFonts& sized = fontsFor(scale);
    // Glyph surfaces start at the font's ascent above the baseline; move up so the top of the
    // capitals lands on `y`.
    const int top = y - (sized.ascent - sized.capHeight);
    int penX = x;
    for (const auto& [cp, offset] : codepoints(text)) {
        (void)offset;
        Glyph& glyph = glyphFor(sized, cp, scale);
        if (glyph.fontIndex >= 0 && !glyph.texture && glyph.drawn != ' ') {
            TTF_Font* font = face(sized, static_cast<size_t>(glyph.fontIndex), scale);
            SDL_Surface* surface = TTF_RenderGlyph32_Blended(font, glyph.drawn, SDL_Color{255, 255, 255, 255});
            if (surface) {
                glyph.texture = SDL_CreateTextureFromSurface(renderer, surface);
                glyph.width = surface->w;
                glyph.height = surface->h;
                SDL_FreeSurface(surface);
                if (glyph.texture) {
                    SDL_SetTextureBlendMode(glyph.texture, SDL_BLENDMODE_BLEND);
                }
            }
        }
        if (glyph.texture) {
            SDL_SetTextureColorMod(glyph.texture, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(glyph.texture, color.a);
            const SDL_Rect dst{penX, top, glyph.width, glyph.height};
            SDL_RenderCopy(renderer, glyph.texture, nullptr, &dst);
        }
        penX += glyph.advance;
    }
}

int textWidth(const std::string& text, int scale) {
    int width = 0;
    for (const auto& [cp, offset] : codepoints(text)) {
        (void)offset;
        width += advanceOf(cp, scale);
    }
    return width;
}

int capHeight(int scale) {
    return g.ttfOpen ? fontsFor(scale).capHeight : 0;
}

std::string fitText(const std::string& text, int maxWidth, int scale) {
    if (textWidth(text, scale) <= maxWidth) {
        return text;
    }
    const int budget = maxWidth - textWidth(kEllipsis, scale);
    int width = 0;
    size_t cut = 0;
    for (const auto& [cp, offset] : codepoints(text)) {
        const int advance = advanceOf(cp, scale);
        if (width + advance > budget) {
            cut = offset;
            break;
        }
        width += advance;
    }
    std::string out = text.substr(0, cut);
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out + kEllipsis;
}

std::vector<std::string> wrapText(const std::string& text, int maxWidth, int scale) {
    std::vector<std::string> lines;
    std::string line;
    int lineWidth = 0;
    const int spaceWidth = advanceOf(' ', scale);
    auto flush = [&]() {
        if (!line.empty()) {
            lines.push_back(line);
        }
        line.clear();
        lineWidth = 0;
    };
    auto addWord = [&](std::string word) {
        int wordWidth = textWidth(word, scale);
        if (!line.empty() && lineWidth + spaceWidth + wordWidth > maxWidth) {
            flush();
        }
        // A word longer than a whole line is split between characters.
        while (line.empty() && wordWidth > maxWidth) {
            int width = 0;
            size_t cut = 0;
            for (const auto& [cp, offset] : codepoints(word)) {
                const int advance = advanceOf(cp, scale);
                if (width + advance > maxWidth && offset > 0) {
                    cut = offset;
                    break;
                }
                width += advance;
            }
            if (cut == 0) {
                break;
            }
            lines.push_back(word.substr(0, cut));
            word.erase(0, cut);
            wordWidth = textWidth(word, scale);
        }
        if (!line.empty()) {
            line += ' ';
            lineWidth += spaceWidth;
        }
        line += word;
        lineWidth += wordWidth;
    };
    // Newlines end a line; other runs of whitespace are one space.
    std::string word;
    for (char c : text) {
        if (c == '\n' || std::isspace(static_cast<unsigned char>(c))) {
            if (!word.empty()) {
                addWord(std::move(word));
                word.clear();
            }
            if (c == '\n') {
                flush();
            }
        } else {
            word.push_back(c);
        }
    }
    if (!word.empty()) {
        addWord(std::move(word));
    }
    flush();
    return lines;
}

} // namespace romm::ui
