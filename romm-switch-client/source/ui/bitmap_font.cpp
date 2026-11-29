#include "romm/ui/bitmap_font.hpp"

#include "romm/logger.hpp"
#include "romm/text.hpp"

#include <array>
#include <cstdio>
#include <sstream>

namespace romm::ui {

namespace {

// One 5x7 cell. Each row keeps its pixels in the low 5 bits, most significant bit leftmost.
struct Glyph {
    uint8_t rows[kGlyphHeight];
};

constexpr uint8_t kRowMask = 0x1F;
constexpr size_t kPrintableAsciiCount = 96; // ' ' (32) through DEL (127)

// Stand-in byte for O/o with a macron (as in "Okami"); the built-in font draws it specially.
constexpr char kOMacronMarker = '\x01';

// Built-in fallback: space, digits, then A-Z (lower case reuses the capitals).
const Glyph kFont[37] = {
    /* Space */ {{0, 0, 0, 0, 0, 0, 0}},
    /* 0 */ {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    /* 1 */ {{0x04, 0x0C, 0x14, 0x04, 0x04, 0x04, 0x1F}},
    /* 2 */ {{0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    /* 3 */ {{0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E}},
    /* 4 */ {{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    /* 5 */ {{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    /* 6 */ {{0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    /* 7 */ {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    /* 8 */ {{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    /* 9 */ {{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    /* A */ {{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    /* B */ {{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    /* C */ {{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    /* D */ {{0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    /* E */ {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    /* F */ {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    /* G */ {{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E}},
    /* H */ {{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    /* I */ {{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    /* J */ {{0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}},
    /* K */ {{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    /* L */ {{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    /* M */ {{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    /* N */ {{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    /* O */ {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    /* P */ {{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    /* Q */ {{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    /* R */ {{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    /* S */ {{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    /* T */ {{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    /* U */ {{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    /* V */ {{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    /* W */ {{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    /* X */ {{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    /* Y */ {{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    /* Z */ {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
};
constexpr int kFontDigitsStart = 1;
constexpr int kFontLettersStart = 11;

// Punctuation glyphs (5x7)
const Glyph kEqGlyph = {{0x00, 0x00, 0x0E, 0x00, 0x0E, 0x00, 0x00}};
const Glyph kDotGlyph = {{0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}};
const Glyph kColonGlyph = {{0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}};
const Glyph kPercentGlyph = {{0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}}; // from HD44780
const Glyph kBangGlyph = {{0x04, 0x04, 0x04, 0x04, 0x00, 0x00, 0x04}};
const Glyph kQuestionGlyph = {{0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}};
const Glyph kSlashGlyph = {{0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}};
const Glyph kPlusGlyph = {{0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}};
const Glyph kMinusGlyph = {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}};
const Glyph kStarGlyph = {{0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}};
const Glyph kHashGlyph = {{0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}};
const Glyph kDollarGlyph = {{0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}};
const Glyph kLParenGlyph = {{0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}};
const Glyph kRParenGlyph = {{0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}};
const Glyph kCommaGlyph = {{0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}};
// O with a macron (U+014C/U+014D); the same shape serves both cases at this size.
const Glyph kOMacron = {{0x1F, 0x0E, 0x11, 0x11, 0x11, 0x11, 0x0E}};

// Glyphs from romfs:/HD44780_font.txt, indexed from ' '. Replaces the built-in set once loaded.
std::array<Glyph, 192> gHdFont{};
bool gHdFontLoaded = false;
size_t gHdFontCount = 0;

const Glyph* punctuationGlyph(char c) {
    switch (c) {
        case '=':
            return &kEqGlyph;
        case '.':
            return &kDotGlyph;
        case ':':
            return &kColonGlyph;
        case '%':
            return &kPercentGlyph;
        case '!':
            return &kBangGlyph;
        case '?':
            return &kQuestionGlyph;
        case '/':
            return &kSlashGlyph;
        case '+':
            return &kPlusGlyph;
        case '-':
            return &kMinusGlyph;
        case '*':
            return &kStarGlyph;
        case '#':
            return &kHashGlyph;
        case '$':
            return &kDollarGlyph;
        case '(':
            return &kLParenGlyph;
        case ')':
            return &kRParenGlyph;
        case ',':
            return &kCommaGlyph;
        default:
            return nullptr;
    }
}

const Glyph& glyphFor(char c) {
    if (c == kOMacronMarker) {
        return kOMacron;
    }
    const unsigned char uc = static_cast<unsigned char>(c);
    if (gHdFontLoaded && uc >= ' ') {
        const size_t idx = uc - ' ';
        if (idx < gHdFontCount) {
            return gHdFont[idx];
        }
    }
    if (const Glyph* punctuation = punctuationGlyph(c)) {
        return *punctuation;
    }
    if (c >= '0' && c <= '9') {
        return kFont[kFontDigitsStart + (c - '0')];
    }
    if (c >= 'A' && c <= 'Z') {
        return kFont[kFontLettersStart + (c - 'A')];
    }
    if (c >= 'a' && c <= 'z') {
        return kFont[kFontLettersStart + (c - 'a')];
    }
    return kFont[0]; // space, and anything we cannot draw
}

// Map UTF-8 text onto the glyph set: keep O-macron (precomposed or O + U+0304) via the marker,
// fold other accented Latin letters to ASCII, and show '?' for anything else.
std::string toGlyphText(const std::string& text) {
    std::string glyphs;
    glyphs.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        if (!decodeUtf8(text, i, cp)) {
            break;
        }
        if (cp == 0x014C || cp == 0x014D) {
            glyphs.push_back(kOMacronMarker);
            continue;
        }
        if (cp == 'O' || cp == 'o') {
            size_t peek = i;
            uint32_t nextCp = 0;
            if (decodeUtf8(text, peek, nextCp) && nextCp == 0x0304) {
                i = peek; // consume the combining macron
                glyphs.push_back(kOMacronMarker);
                continue;
            }
            glyphs.push_back(static_cast<char>(cp));
            continue;
        }
        if (cp < 0x80) {
            glyphs.push_back(static_cast<char>(cp));
            continue;
        }
        if (isCombiningMark(cp)) {
            continue; // a mark with no base letter we could keep
        }
        const char mapped = foldCodepointToAscii(cp);
        glyphs.push_back(mapped != 0 ? mapped : '?');
    }
    return glyphs;
}

} // namespace

bool loadHd44780Font(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    std::string contents;
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        contents.append(buf, n);
    }
    fclose(f);
    // Start parsing after the fontdata declaration to avoid comments like "[cursor]".
    size_t startPos = contents.find("fontdata");
    if (startPos == std::string::npos) {
        startPos = 0;
    }
    std::istringstream lines(contents.substr(startPos));
    std::string line;
    size_t idx = 0;
    while (std::getline(lines, line) && idx < gHdFont.size()) {
        // Expect lines like: [  0,   0,   0,   0,   0,   0,   0, ],
        auto lb = line.find('[');
        auto rb = line.find(']');
        if (lb == std::string::npos || rb == std::string::npos || rb <= lb + 1) {
            continue;
        }
        std::string inside = line.substr(lb + 1, rb - lb - 1);
        std::istringstream ss(inside);
        int val = 0;
        int row = 0;
        Glyph g{};
        while (ss >> val) {
            if (row < kGlyphHeight) {
                g.rows[row] = static_cast<uint8_t>(val & kRowMask);
            }
            row++;
            if (ss.peek() == ',') {
                ss.get();
            }
        }
        if (row >= kGlyphHeight) {
            gHdFont[idx] = g;
            idx++;
        }
    }
    gHdFontCount = idx;
    // Require at least the printable ASCII set, or the file is not the font we expect.
    if (idx >= kPrintableAsciiCount && idx <= gHdFont.size()) {
        gHdFontLoaded = true;
        romm::logLine("Loaded HD44780 font from romfs (" + std::to_string(idx) + " glyphs)");
        return true;
    }
    gHdFontLoaded = false;
    gHdFontCount = 0;
    romm::logLine("HD44780 font present but invalid glyph count (" + std::to_string(idx) + "); using built-in glyphs.");
    return false;
}

void drawText(SDL_Renderer* renderer, int x, int y, const std::string& text, SDL_Color color, int scale) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    // The leading inset keeps the left-most pixel column clear of panel edges.
    int cursor = x + textInset(scale);
    const int spacing = scale;
    for (char c : toGlyphText(text)) {
        const Glyph& glyph = glyphFor(c);
        cursor += spacing;
        for (int row = 0; row < kGlyphHeight; ++row) {
            const uint8_t bits = glyph.rows[row];
            for (int col = 0; col < kGlyphWidth; ++col) {
                if (bits & (1 << (kGlyphWidth - 1 - col))) {
                    SDL_Rect pixel{cursor + col * scale, y + row * scale, scale, scale};
                    SDL_RenderFillRect(renderer, &pixel);
                }
            }
        }
        cursor += kGlyphWidth * scale + spacing;
    }
}

} // namespace romm::ui
