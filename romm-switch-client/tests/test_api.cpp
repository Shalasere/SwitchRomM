#include "catch.hpp"
#include "api_test_hooks.hpp"
#include "romm/config.hpp"

TEST_CASE("parseHttpUrl variants (legacy runner parity)") {
    std::string host, port, path, err;
    bool ok = romm::parseHttpUrl("http://example.com:8080/path?x=1", host, port, path, err);
    REQUIRE(ok);
    REQUIRE(host == "example.com");
    REQUIRE(port == "8080");
    REQUIRE(path == "/path?x=1");

    host.clear();
    port.clear();
    path.clear();
    err.clear();
    ok = romm::parseHttpUrl("https://good.com", host, port, path, err);
    REQUIRE(ok);
    REQUIRE(host == "good.com");
    REQUIRE(port == "443");
    REQUIRE(path == "/");
}

TEST_CASE("parseHttpUrl supports https explicit port and query path") {
    std::string host, port, path, err;
    bool ok = romm::parseHttpUrl("https://secure.example.net:9443/api/v1?q=1", host, port, path, err);
    REQUIRE(ok);
    REQUIRE(host == "secure.example.net");
    REQUIRE(port == "9443");
    REQUIRE(path == "/api/v1?q=1");
}

TEST_CASE("parseHttpUrl rejects unsupported scheme (legacy runner parity)") {
    std::string host, port, path, err;
    bool ok = romm::parseHttpUrl("ftp://example.com/file", host, port, path, err);
    REQUIRE_FALSE(ok);
    REQUIRE(err == "URL must start with http:// or https://");
}

TEST_CASE("decodeChunkedBody mirrors legacy assertions") {
    std::string decoded;
    std::string body = "4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n";
    REQUIRE(romm::decodeChunkedBody(body, decoded));
    REQUIRE(decoded == "Wikipedia");

    decoded.clear();
    std::string bad = "4\r\nWiki\r\nZ\r\nbad\r\n0\r\n\r\n"; // malformed chunk size
    REQUIRE_FALSE(romm::decodeChunkedBody(bad, decoded));
}

TEST_CASE("DetailedRom fallback uses the current file route and file id") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    game.id = "13";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"({"files":[
        {"id":9,"file_name":"Mega Man Zero 2 (USA).gba","file_size_bytes":8388608}
    ]})",
                                       game, err));
    REQUIRE(game.files.size() == 1);
    REQUIRE(game.files[0].url == "https://romm.example/api/roms/9/files/content/Mega%20Man%20Zero%202%20%28USA%29.gba");
    REQUIRE(game.fileId == "9");
    REQUIRE(game.downloadUrl == game.files[0].url);
}

TEST_CASE("DetailedRom builds separate encoded file URLs with trailing server slash") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example/";
    romm::Game game;
    game.id = "99";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"({"files":[
        {"id":"21","file_name":"disc 1/game.bin","file_size_bytes":100},
        {"id":22,"file_name":"disc+2.bin","file_size_bytes":200}
    ]})",
                                       game, err));
    REQUIRE(game.files.size() == 2);
    REQUIRE(game.files[0].url == "https://romm.example/api/roms/21/files/content/disc%201%2Fgame.bin");
    REQUIRE(game.files[1].url == "https://romm.example/api/roms/22/files/content/disc%2B2.bin");
}

TEST_CASE("DetailedRom preserves server-provided download URLs") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    game.id = "99";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"({"files":[
        {"id":21,"file_name":"a.bin","file_size_bytes":100,
         "download_url":"/api/roms/99/content/a.bin?file_ids=21"},
        {"id":22,"file_name":"b.bin","file_size_bytes":200,
         "download_url":"https://cdn.example/b%20file.bin?token=a%2Bb"}
    ]})",
                                       game, err));
    REQUIRE(game.files.size() == 2);
    REQUIRE(game.files[0].url == "https://romm.example/api/roms/99/content/a.bin?file_ids=21");
    REQUIRE(game.files[1].url == "https://cdn.example/b%20file.bin?token=a%2Bb");
}

TEST_CASE("DetailedRom rejects missing or unusable files") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    std::string err;
    REQUIRE_FALSE(romm::parseDetailedRomTest(cfg, "{}", game, err));
    REQUIRE_FALSE(err.empty());
    REQUIRE_FALSE(romm::parseDetailedRomTest(cfg, R"({"files":[
        {"file_name":"a.bin","file_size_bytes":100}
    ]})",
                                             game, err));
    REQUIRE(game.files.empty());
}
