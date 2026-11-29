#include "catch.hpp"
#include "romm/planner.hpp"
#include "romm/platform_prefs.hpp"

namespace {
romm::RomFile file(const std::string& id, const std::string& name, uint64_t size, const std::string& path = "",
                   const std::string& category = "game") {
    romm::RomFile f;
    f.id = id;
    f.name = name;
    f.path = path;
    f.sizeBytes = size;
    f.url = "https://romm.example/file/" + id;
    f.category = category;
    return f;
}
} // namespace

TEST_CASE("Bundle planner keeps root cue and tracks together and totals all bytes") {
    romm::Game game;
    game.files = {file("1", "game.cue", 100, "game.cue"), file("2", "track.bin", 5000, "track.bin"),
                  file("3", "readme.txt", 50, "readme.txt")};
    const auto plan = romm::buildBundleFromGame(game, romm::defaultPlatformPrefs());
    REQUIRE(plan.files.size() == 2);
    REQUIRE(plan.totalSize() == 5100);
    REQUIRE(plan.files[0].fileId == "1");
    REQUIRE(plan.files[1].relativePath == "track.bin");
}

TEST_CASE("Bundle planner selects the best directory and penalizes avoided bundles") {
    romm::Game game;
    game.platformSlug = "psx";
    game.files = {file("1", "game.cue", 100, "good/game.cue"), file("2", "track.bin", 5000, "good/track.bin"),
                  file("3", "demo.cue", 9000, "demo/demo.cue")};
    auto prefs = romm::defaultPlatformPrefs();
    prefs.bySlug["psx"].avoidNameTokens = {"demo"};
    const auto plan = romm::buildBundleFromGame(game, prefs);
    REQUIRE(plan.files.size() == 2);
    REQUIRE(plan.totalSize() == 5100);
}

TEST_CASE("Single file preference still respects avoided names") {
    romm::Game game;
    game.platformSlug = "switch";
    game.files = {file("1", "demo.xci", 9000), file("2", "game.nsp", 5000)};
    auto prefs = romm::defaultPlatformPrefs();
    prefs.bySlug["switch"].avoidNameTokens = {"demo"};
    const auto plan = romm::buildBundleFromGame(game, prefs);
    REQUIRE(plan.files.size() == 1);
    REQUIRE(plan.files[0].fileId == "2");
}

TEST_CASE("Non-game files do not become fallback downloads") {
    romm::Game game;
    game.files = {file("1", "patch.nsp", 100, "", "update")};
    game.downloadUrl = game.files[0].url;
    REQUIRE(romm::buildBundleFromGame(game, romm::defaultPlatformPrefs()).files.empty());
}

TEST_CASE("All files mode retains multiple discs and ignores documentation") {
    romm::Game game;
    game.files = {file("1", "disc1.chd", 100), file("2", "disc2.chd", 200), file("3", "readme.txt", 10)};
    auto prefs = romm::defaultPlatformPrefs();
    prefs.defaultMode = "all_files";
    const auto plan = romm::buildBundleFromGame(game, prefs);
    REQUIRE(plan.files.size() == 2);
    REQUIRE(plan.totalSize() == 300);
}

TEST_CASE("Shipped romfs platform preferences parse with per-platform rules") {
    // Run from tests/ (like the sample-config test); this is the file packed into the NRO's RomFS.
    romm::PlatformPrefs prefs;
    std::string err;
    REQUIRE(romm::loadPlatformPrefs("romfs", "", "../romfs/platform_prefs.json", prefs, err));
    REQUIRE(prefs.bySlug.count("psx") == 1);
    REQUIRE(prefs.bySlug.at("psx").mode == "bundle_best");
    REQUIRE(prefs.bySlug.at("psx").preferExt.front() == ".chd");
    REQUIRE(prefs.bySlug.at("switch").mode == "single_best");
    REQUIRE(prefs.bySlug.size() > 10);
}

TEST_CASE("Bundle planner keeps a flat multi-disc set under its plain file names") {
    romm::Game game;
    game.platformSlug = "psx";
    game.files = {file("1", "Fear Effect (USA) (Disc 1).chd", 300, "Fear Effect (USA) (Disc 1).chd"),
                  file("2", "Fear Effect (USA) (Disc 2).chd", 200, "Fear Effect (USA) (Disc 2).chd"),
                  file("3", "Fear Effect (USA).m3u", 124, "Fear Effect (USA).m3u")};
    const auto plan = romm::buildBundleFromGame(game, romm::defaultPlatformPrefs());
    REQUIRE(plan.files.size() == 3);
    for (const auto& f : plan.files) {
        REQUIRE(f.relativePath == f.name);
    }
}

TEST_CASE("Bundle planner keeps a nested folder game whole when its root has files") {
    romm::Game game;
    game.platformSlug = "ps3";
    game.files = {file("1", "PS3_DISC.SFB", 10, "PS3_DISC.SFB"),
                  file("2", "EBOOT.BIN", 500, "PS3_GAME/USRDIR/EBOOT.BIN"),
                  file("3", "DEMOINTRO.PAM", 20, "PS3_GAME/USRDIR/MOVIES/NTSC/DEMOINTRO.PAM"),
                  file("4", "DEMOINTRO.PAM", 30, "PS3_GAME/USRDIR/MOVIES/PAL/DEMOINTRO.PAM")};
    auto prefs = romm::defaultPlatformPrefs();
    prefs.bySlug["ps3"].mode = "bundle_best";
    const auto plan = romm::buildBundleFromGame(game, prefs);
    REQUIRE(plan.files.size() == 4);
    REQUIRE(plan.totalSize() == 560);
    REQUIRE(plan.files[2].relativePath == "PS3_GAME/USRDIR/MOVIES/NTSC/DEMOINTRO.PAM");
    REQUIRE(plan.files[3].relativePath == "PS3_GAME/USRDIR/MOVIES/PAL/DEMOINTRO.PAM");
}

TEST_CASE("All files mode keeps nested relative paths") {
    romm::Game game;
    game.files = {file("1", "game.iso", 100, "game.iso"), file("2", "disc2.iso", 200, "extra/disc2.iso")};
    auto prefs = romm::defaultPlatformPrefs();
    prefs.defaultMode = "all_files";
    const auto plan = romm::buildBundleFromGame(game, prefs);
    REQUIRE(plan.files.size() == 2);
    REQUIRE(plan.files[1].relativePath == "extra/disc2.iso");
}
