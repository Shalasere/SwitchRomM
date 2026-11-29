#include "catch.hpp"
#include "api_test_hooks.hpp"
#include "romm/config.hpp"
#include "romm/errors.hpp"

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

// RomM 5.4 file objects carry no "path": only file_name, file_path (the containing folder),
// full_path and missing_from_fs, next to the ROM's own full_path.
TEST_CASE("DetailedRom keeps a flat multi-disc RomM 5.4 game's plain file names") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    game.id = "5243";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"json({"id":5243,"fs_path":"roms/ps","fs_name":"Fear Effect (USA)",
        "full_path":"roms/ps/Fear Effect (USA)","has_multiple_files":true,"files":[
        {"id":598363,"file_name":"Fear Effect (USA) (Disc 1).chd","file_path":"roms/ps/Fear Effect (USA)",
         "full_path":"roms/ps/Fear Effect (USA)/Fear Effect (USA) (Disc 1).chd","file_size_bytes":300,
         "is_top_level":true,"category":"game","missing_from_fs":false},
        {"id":598364,"file_name":"Fear Effect (USA) (Disc 2).chd","file_path":"roms/ps/Fear Effect (USA)",
         "full_path":"roms/ps/Fear Effect (USA)/Fear Effect (USA) (Disc 2).chd","file_size_bytes":200,
         "is_top_level":true,"category":"game","missing_from_fs":null},
        {"id":598367,"file_name":"Fear Effect (USA).m3u","file_path":"roms/ps/Fear Effect (USA)",
         "full_path":"roms/ps/Fear Effect (USA)/Fear Effect (USA).m3u","file_size_bytes":124,
         "is_top_level":true,"category":"game"}
    ]})json",
                                       game, err));
    REQUIRE(game.files.size() == 3);
    REQUIRE(game.files[0].path == "Fear Effect (USA) (Disc 1).chd");
    REQUIRE(game.files[1].path == "Fear Effect (USA) (Disc 2).chd");
    REQUIRE(game.files[2].path == "Fear Effect (USA).m3u");
}

TEST_CASE("DetailedRom keeps subfolders of a nested RomM 5.4 game") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    game.id = "4183";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg,
                                       R"json({"id":4183,"fs_path":"roms/ps3","full_path":"roms/ps3/LEGO BLES00121",
        "has_multiple_files":true,"files":[
        {"id":1,"file_name":"PS3_DISC.SFB","file_path":"roms/ps3/LEGO BLES00121",
         "full_path":"roms/ps3/LEGO BLES00121/PS3_DISC.SFB","file_size_bytes":10,"category":"game"},
        {"id":2,"file_name":"DEMOINTRO.PAM","file_path":"roms/ps3/LEGO BLES00121/PS3_GAME/USRDIR/MOVIES/NTSC",
         "full_path":"roms/ps3/LEGO BLES00121/PS3_GAME/USRDIR/MOVIES/NTSC/DEMOINTRO.PAM","file_size_bytes":20,
         "category":null},
        {"id":3,"file_name":"DEMOINTRO.PAM","file_path":"roms/ps3/LEGO BLES00121/PS3_GAME/USRDIR/MOVIES/PAL",
         "file_size_bytes":30,"category":null}
    ]})json",
                                       game, err));
    REQUIRE(game.files.size() == 3);
    REQUIRE(game.files[0].path == "PS3_DISC.SFB");
    REQUIRE(game.files[1].path == "PS3_GAME/USRDIR/MOVIES/NTSC/DEMOINTRO.PAM");
    // Without full_path, file_path + file_name gives the same answer.
    REQUIRE(game.files[2].path == "PS3_GAME/USRDIR/MOVIES/PAL/DEMOINTRO.PAM");
}

TEST_CASE("DetailedRom uses the file name for a single-file RomM ROM and still honours a legacy path") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"json({"full_path":"roms/gba/Game (USA).gba","files":[
        {"id":7,"file_name":"Game (USA).gba","file_path":"roms/gba","full_path":"roms/gba/Game (USA).gba",
         "file_size_bytes":100,"category":"game"}
    ]})json",
                                       game, err));
    REQUIRE(game.files.size() == 1);
    REQUIRE(game.files[0].path == "Game (USA).gba");

    REQUIRE(romm::parseDetailedRomTest(cfg, R"json({"full_path":"roms/psx/Game","files":[
        {"id":8,"file_name":"track.bin","path":"/disc1/track.bin","full_path":"roms/psx/Game/other/track.bin",
         "file_size_bytes":100}
    ]})json",
                                       game, err));
    REQUIRE(game.files.size() == 1);
    REQUIRE(game.files[0].path == "disc1/track.bin");
}

TEST_CASE("DetailedRom refuses a game whose files RomM marks missing") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    std::string err;
    REQUIRE_FALSE(romm::parseDetailedRomTest(cfg, R"json({"full_path":"roms/ps/Game","files":[
        {"id":1,"file_name":"Game (Disc 1).chd","file_path":"roms/ps/Game","file_size_bytes":100,
         "category":"game","missing_from_fs":false},
        {"id":2,"file_name":"Game (Disc 2).chd","file_path":"roms/ps/Game","file_size_bytes":100,
         "category":"game","missing_from_fs":true}
    ]})json",
                                             game, err));
    REQUIRE(err == "\"Game (Disc 2).chd\" is missing on the server; rescan the library in RomM");
    const auto info = romm::classifyError(err, romm::ErrorCategory::Data);
    REQUIRE(info.code == romm::ErrorCode::InvalidData);
    REQUIRE(info.userMessage == "Files are missing on the server; rescan the library in RomM.");

    REQUIRE_FALSE(romm::parseDetailedRomTest(cfg, R"json({"files":[
        {"id":1,"file_name":"a.chd","file_size_bytes":100,"missing_from_fs":true},
        {"id":2,"file_name":"b.chd","file_size_bytes":100,"missing_from_fs":true},
        {"id":3,"file_name":"c.chd","file_size_bytes":100,"missing_from_fs":true}
    ]})json",
                                             game, err));
    REQUIRE(err == "\"a.chd\" and 2 more files are missing on the server; rescan the library in RomM");
}

TEST_CASE("DetailedRom skips a missing DLC file but keeps the game") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"json({"full_path":"roms/xbox360/Game","files":[
        {"id":1,"file_name":"Game.iso","file_path":"roms/xbox360/Game","file_size_bytes":100,"category":"game"},
        {"id":2,"file_name":"0123ABCD","file_path":"roms/xbox360/Game/dlc/Pack","file_size_bytes":50,
         "category":"dlc","missing_from_fs":true}
    ]})json",
                                       game, err));
    REQUIRE(game.files.size() == 1);
    REQUIRE(game.files[0].id == "1");
}

TEST_CASE("DetailedRom keeps the largest .xci/.nsp as primary regardless of extension case") {
    romm::Config cfg;
    cfg.serverUrl = "https://romm.example";
    romm::Game game;
    game.id = "7";
    std::string err;
    REQUIRE(romm::parseDetailedRomTest(cfg, R"({"files":[
        {"id":1,"file_name":"GAME.XCI","file_size_bytes":4000},
        {"id":2,"file_name":"update.nsp","file_size_bytes":100},
        {"id":3,"file_name":"manual.pdf","file_size_bytes":9000}
    ]})",
                                       game, err));
    REQUIRE(game.files.size() == 3);
    REQUIRE(game.fileId == "1");
    REQUIRE(game.fsName == "GAME.XCI");
    REQUIRE(game.sizeBytes == 4000);
}
