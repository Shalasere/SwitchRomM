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

TEST_CASE("Deeply nested JSON is rejected instead of overflowing the stack") {
    mini::Object obj;
    std::string ok = "{\"a\":" + std::string(40, '[') + std::string(40, ']') + "}";
    REQUIRE(mini::parse(ok, obj));
    std::string deep = "{\"a\":" + std::string(200000, '[') + "}";
    REQUIRE_FALSE(mini::parse(deep, obj));
    mini::Array arr;
    REQUIRE_FALSE(mini::parse(std::string(200000, '['), arr));
}

TEST_CASE("Numbers with an exponent keep their value") {
    mini::Object obj;
    REQUIRE(mini::parse("{\"expires_in\":1e3,\"big\":1e30,\"neg\":-2.5E2}", obj));
    REQUIRE(obj["expires_in"].number == 1000);
    REQUIRE(obj["big"].number == INT64_MAX);
    REQUIRE(obj["neg"].number == -250);
}
