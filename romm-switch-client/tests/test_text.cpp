#include "catch.hpp"
#include "romm/text.hpp"

TEST_CASE("UTF-8 decoding walks multi-byte code points and survives bad bytes") {
    const std::string s = "a\xC3\xA9\xE2\x80\x94\xF0\x9F\x8E\xAE\xFF";
    size_t pos = 0;
    uint32_t cp = 0;
    REQUIRE(romm::decodeUtf8(s, pos, cp));
    REQUIRE(cp == 'a');
    REQUIRE(romm::decodeUtf8(s, pos, cp));
    REQUIRE(cp == 0x00E9);
    REQUIRE(romm::decodeUtf8(s, pos, cp));
    REQUIRE(cp == 0x2014);
    REQUIRE(romm::decodeUtf8(s, pos, cp));
    REQUIRE(cp == 0x1F3AE);
    REQUIRE(romm::decodeUtf8(s, pos, cp));
    REQUIRE(cp == '?'); // invalid lead byte
    REQUIRE_FALSE(romm::decodeUtf8(s, pos, cp));
}

TEST_CASE("Display folding maps accents and typographic punctuation to ASCII") {
    REQUIRE(romm::foldUtf8ToAscii("Pok\xC3\xA9mon \xE2\x80\x93 Red", true) == "Pokemon - Red");
    REQUIRE(romm::foldUtf8ToAscii("\xE2\x80\x9CHi\xE2\x80\x9D\xE2\x80\xA6", true) == "\"Hi\".");
    REQUIRE(romm::foldUtf8ToAscii("e\xCC\x81", true) == "e"); // combining acute is dropped
    REQUIRE(romm::foldUtf8ToAscii("\xE3\x82\xBC", true) == "?");
    REQUIRE(romm::foldUtf8ToAscii("\xE3\x82\xBC", false).empty());
    REQUIRE(romm::foldUtf8ToAscii("tab\there", false) == "tab here");
}

TEST_CASE("Search normalization is lower-case, accent-free and single-spaced") {
    REQUIRE(romm::normalizeSearchText("  Pok\xC3\xA9mon -- Red/Blue_ ") == "pokemon red blue");
    REQUIRE(romm::normalizeSearchText("Zelda: Link's Awakening!") == "zelda links awakening");
    REQUIRE(romm::normalizeSearchText("").empty());
}

TEST_CASE("Human-readable sizes use 1024-based units with one decimal") {
    REQUIRE(romm::humanSize(0) == "0.0 B");
    REQUIRE(romm::humanSize(1536) == "1.5 KB");
    REQUIRE(romm::humanSize(5ULL * 1024 * 1024 * 1024) == "5.0 GB");
    REQUIRE(romm::humanSize(3ULL * 1024 * 1024 * 1024 * 1024 * 1024) == "3072.0 TB");
}
