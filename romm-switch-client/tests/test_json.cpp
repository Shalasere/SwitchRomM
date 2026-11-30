#include "catch.hpp"
#include "romm/json.hpp"

#include <string>
#include <vector>

namespace {

std::string parseTitle(const std::string& text) {
    romm::json::Document doc;
    REQUIRE(doc.parse(text));
    REQUIRE(doc.root()["t"].isString());
    return *doc.root()["t"].string();
}

} // namespace

TEST_CASE("JSON strings decode the standard escapes") {
    REQUIRE(parseTitle(R"({"t":"a\"b\\c\/d"})") == "a\"b\\c/d");
    REQUIRE(parseTitle(R"({"t":"x\ty\r\nz\b\f"})") == "x\ty\r\nz\b\f");
}

TEST_CASE("JSON \\u escapes become UTF-8, including surrogate pairs") {
    REQUIRE(parseTitle(R"({"t":"Pokémon"})") == "Pok\xC3\xA9mon");
    REQUIRE(parseTitle(R"({"t":"ゼルダ"})") == "\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80");
    REQUIRE(parseTitle(R"({"t":"🎮"})") == "\xF0\x9F\x8E\xAE"); // U+1F3AE video game
    REQUIRE(parseTitle("{\"t\":\"raw \xC3\xA9 utf8\"}") == "raw \xC3\xA9 utf8");
}

TEST_CASE("JSON with bad UTF-8 in a string is still read") {
    // Scraped titles sometimes carry Latin-1 bytes; one bad title must not lose a whole page.
    REQUIRE(parseTitle("{\"t\":\"caf\xE9\"}") == "caf\xE9");
}

TEST_CASE("JSON rejects malformed input") {
    romm::json::Document doc;
    std::string error;
    REQUIRE_FALSE(doc.parse(R"({"t":"bad \x"})", &error));
    REQUIRE_FALSE(error.empty());
    REQUIRE_FALSE(doc.parse(R"({"t":"short \u12"})"));
    REQUIRE_FALSE(doc.parse(R"({"t":"unterminated)"));
    REQUIRE_FALSE(doc.parse(""));
    REQUIRE_FALSE(doc.root()); // a failed parse leaves no document
}

TEST_CASE("Hand-edited config JSON may have comments and trailing commas") {
    romm::json::Document doc;
    REQUIRE(doc.parse("\xEF\xBB\xBF{\n  // server\n  \"server_url\": \"http://x\",\n}"));
    REQUIRE(doc.root()["server_url"].stringOr() == "http://x");
}

TEST_CASE("Deep nesting parses without recursion") {
    romm::json::Document doc;
    REQUIRE(doc.parse("{\"a\":" + std::string(20000, '[') + std::string(20000, ']') + "}"));
    REQUIRE_FALSE(doc.parse(std::string(200000, '[')));
}

TEST_CASE("Numbers read as integers whatever their form") {
    romm::json::Document doc;
    REQUIRE(doc.parse(R"({"expires_in":1e3,"big":1e30,"neg":-2.5E2,"id":4321,"huge":18446744073709551615})"));
    const romm::json::Value root = doc.root();
    REQUIRE(root["expires_in"].integer() == 1000);
    REQUIRE(root["big"].integer() == INT64_MAX);
    REQUIRE(root["neg"].integer() == -250);
    REQUIRE(root["id"].integer() == 4321);
    REQUIRE(root["huge"].integer() == INT64_MAX);
    REQUIRE_FALSE(root["missing"].integer());
    REQUIRE_FALSE(root["id"].string());
}

TEST_CASE("Missing keys and wrong types are empty, not errors") {
    romm::json::Document doc;
    REQUIRE(doc.parse(R"({"s":"x","n":1,"b":true,"z":null,"a":[1,2],"o":{"k":"v"}})"));
    const romm::json::Value root = doc.root();
    REQUIRE_FALSE(root["nope"]);
    REQUIRE_FALSE(root["nope"]["deeper"]);
    REQUIRE(root["b"].boolean() == true);
    REQUIRE_FALSE(root["n"].boolean());
    REQUIRE(root["z"].isNull());
    REQUIRE(root["s"].size() == 0);
    REQUIRE(root["a"].size() == 2);
    REQUIRE(root["o"]["k"].stringOr() == "v");
    REQUIRE_FALSE(root["s"].items().begin() != root["s"].items().end());
}

TEST_CASE("Arrays and objects iterate in document order") {
    romm::json::Document doc;
    REQUIRE(doc.parse(R"({"list":[{"id":1},{"id":2,"x":[9,9]},{"id":3}],"m":{"a":1,"b":{"c":[1]},"d":3}})"));
    std::vector<int64_t> ids;
    for (romm::json::Value item : doc.root()["list"].items()) {
        ids.push_back(item["id"].integer().value_or(-1));
    }
    REQUIRE(ids == std::vector<int64_t>{1, 2, 3});
    std::vector<std::string> keys;
    for (auto [key, value] : doc.root()["m"].members()) {
        keys.push_back(key);
        (void)value;
    }
    REQUIRE(keys == std::vector<std::string>{"a", "b", "d"});
}

TEST_CASE("Written JSON reads back the same values") {
    romm::json::Builder b;
    romm::json::Node root = b.object();
    romm::json::Node list = b.array();
    list.push("one").push(std::string("quote\" and \\ and \n"));
    root.set("title", "Pok\xC3\xA9mon \"Red\"").set("size", static_cast<uint64_t>(5000000000ULL)).set("neg", -3);
    root.set("ok", true)
        .set("items", list)
        .set("control", std::string("a\x01"
                                    "b"));
    root.set("title", "replaced"); // a repeated key replaces the old value
    const std::string text = b.write(root);

    romm::json::Document doc;
    REQUIRE(doc.parse(text));
    const romm::json::Value back = doc.root();
    REQUIRE(back.size() == 6);
    REQUIRE(back["title"].stringOr() == "replaced");
    REQUIRE(back["size"].integer() == 5000000000LL);
    REQUIRE(back["neg"].integer() == -3);
    REQUIRE(back["ok"].boolean() == true);
    REQUIRE(back["items"].size() == 2);
    REQUIRE(back["control"].stringOr() == std::string("a\x01"
                                                      "b"));
    std::vector<std::string> items;
    for (romm::json::Value v : back["items"].items()) {
        items.push_back(v.stringOr());
    }
    REQUIRE(items[1] == "quote\" and \\ and \n");
}
