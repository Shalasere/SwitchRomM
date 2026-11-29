#include "catch.hpp"
#include "mini/json.hpp"

static std::string parseTitle(const std::string& json) {
    mini::Object obj;
    REQUIRE(mini::parse(json, obj));
    REQUIRE(obj.at("t").type == mini::Value::Type::String);
    return obj.at("t").str;
}

TEST_CASE("JSON strings decode the standard escapes") {
    REQUIRE(parseTitle(R"({"t":"a\"b\\c\/d"})") == "a\"b\\c/d");
    REQUIRE(parseTitle(R"({"t":"x\ty\r\nz\b\f"})") == "x\ty\r\nz\b\f");
}

TEST_CASE("JSON \\u escapes become UTF-8, including surrogate pairs") {
    REQUIRE(parseTitle(R"({"t":"Pok\u00e9mon"})") == "Pok\xC3\xA9mon");
    REQUIRE(parseTitle(R"({"t":"\u30BC\u30EB\u30C0"})") == "\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80");
    REQUIRE(parseTitle(R"({"t":"\ud83c\udfae"})") == "\xF0\x9F\x8E\xAE"); // U+1F3AE video game
    REQUIRE(parseTitle(R"({"t":"\ud83c"})") == "\xEF\xBF\xBD");           // lone surrogate -> U+FFFD
    REQUIRE(parseTitle("{\"t\":\"raw \xC3\xA9 utf8\"}") == "raw \xC3\xA9 utf8");
}

TEST_CASE("JSON rejects malformed escapes") {
    mini::Object obj;
    REQUIRE_FALSE(mini::parse(R"({"t":"bad \x"})", obj));
    REQUIRE_FALSE(mini::parse(R"({"t":"short \u12"})", obj));
    REQUIRE_FALSE(mini::parse(R"({"t":"unterminated)", obj));
}
