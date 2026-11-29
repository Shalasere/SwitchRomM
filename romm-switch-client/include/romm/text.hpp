#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Text helpers for the UI. The on-screen font is a small bitmap set, so titles from RomM
// (often accented or punctuated with typographic quotes) are folded to plain ASCII before
// drawing or searching.
namespace romm {

// Decode one UTF-8 code point starting at `pos` and advance `pos` past it.
// Returns false only at end of input; an invalid lead byte decodes as '?' so callers keep going.
bool decodeUtf8(const std::string& s, size_t& pos, uint32_t& codepoint);

// True for U+0300..U+036F, the combining diacritical marks that follow a base letter.
bool isCombiningMark(uint32_t codepoint);

// Closest ASCII character for common Latin-1 / Latin Extended-A letters and typographic
// punctuation (e.g. 'e' for U+00E9, '-' for an en dash). Returns 0 when there is no mapping.
char foldCodepointToAscii(uint32_t codepoint);

// Fold a UTF-8 string to printable ASCII. Unmappable characters become '?' when
// `replaceUnknown` is set and are dropped otherwise.
std::string foldUtf8ToAscii(const std::string& in, bool replaceUnknown);

// Lower-case, accent-free, single-spaced form of a title used for substring search, so
// "Pokémon - Red" and "pokemon red" match.
std::string normalizeSearchText(const std::string& in);

// "1.5 MB"-style size with one decimal, using 1024-based units.
std::string humanSize(uint64_t bytes);

} // namespace romm
