#include "catch.hpp"
#include "romm/download_storage.hpp"
#include "romm/filesystem.hpp"
#include "romm/manifest.hpp"
#include "romm/paths.hpp"

#include <filesystem>
#include <fstream>
#include <random>

namespace fs = std::filesystem;

namespace {
struct TempDownloadDir {
    fs::path root;

    TempDownloadDir() {
        std::random_device rd;
        root = fs::temp_directory_path() / ("romm_fs_test_" + std::to_string(rd()));
        fs::create_directories(root);
    }

    ~TempDownloadDir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p) << "x";
}

romm::Game psxGame() {
    romm::Game g;
    g.id = "5243";
    g.title = "Fear Effect";
    g.platformSlug = "psx";
    return g;
}
} // namespace

TEST_CASE("Download folder names match what earlier releases wrote") {
    romm::Game g;
    g.id = "5";
    g.title = "Adventure Island II: Aliens in Paradise";
    REQUIRE(romm::romFolderName(g) == "Adventure Island II Aliens in Paradise_5");

    // Non-ASCII is dropped consistently, so lookups find the folder that was written.
    g.title = "Pok\xC3\xA9mon Snap";
    REQUIRE(romm::romFolderName(g) == "Pokmon Snap_5");

    g.title.clear();
    REQUIRE(romm::romFolderName(g) == "rom_5");
    REQUIRE(romm::safePathComponent("") == "rom");
    REQUIRE(romm::safePathComponent("a/b\\c:d") == "abcd");
}

TEST_CASE("Server-supplied ids and slugs cannot name the current or parent folder") {
    REQUIRE(romm::safePathComponent(".") == "rom");
    REQUIRE(romm::safePathComponent("..") == "rom");
    REQUIRE(romm::safePathComponent("...") == "rom");
    REQUIRE(romm::safePathComponent("/../") == "rom");
    REQUIRE(romm::safePathComponent("a..b") == "a..b");
    REQUIRE(romm::safePathComponent(".hidden") == ".hidden");

    romm::Config cfg;
    cfg.downloadDir = "sdmc:/romm_cache";
    romm::Game g;
    g.platformSlug = "..";
    g.id = "..";
    g.fileId = ".";
    g.title = "..";
    for (const std::string& p : {romm::romFinalDir(cfg, g), romm::romTempDir(cfg, g)}) {
        INFO(p);
        REQUIRE(p.rfind(cfg.downloadDir + "/", 0) == 0);
        for (const auto& part : fs::path(p)) {
            REQUIRE(part != "..");
            REQUIRE(part != ".");
        }
    }
}

TEST_CASE("A partially downloaded multi-file ROM is not reported complete") {
    TempDownloadDir dir;
    romm::Config cfg;
    cfg.downloadDir = dir.root.string();
    const romm::Game g = psxGame();

    REQUIRE_FALSE(romm::isGameCompletedOnDisk(g, cfg));

    // Disc 1 finished and moved into place while discs 2-4 are still pending.
    romm::markDownloadInProgress(cfg, g);
    touch(fs::path(romm::romFinalDir(cfg, g)) / "Fear Effect (USA) (Disc 1).chd");
    REQUIRE_FALSE(romm::isGameCompletedOnDisk(g, cfg));

    // Every file finished: the marker is cleared and the empty temp folders are removed.
    romm::clearDownloadInProgress(cfg, g);
    REQUIRE(romm::isGameCompletedOnDisk(g, cfg));
    REQUIRE_FALSE(fs::exists(romm::romTempDir(cfg, g)));
    REQUIRE_FALSE(fs::exists(dir.root / "temp" / "psx"));
}

TEST_CASE("Leftover temp state (e.g. a failure manifest) keeps a ROM incomplete") {
    TempDownloadDir dir;
    romm::Config cfg;
    cfg.downloadDir = dir.root.string();
    const romm::Game g = psxGame();

    touch(fs::path(romm::romFinalDir(cfg, g)) / "Fear Effect (USA) (Disc 1).chd");
    touch(fs::path(romm::romTempDir(cfg, g)) / "598364" / "Fear Effect_5243.tmp" / "manifest.json");
    REQUIRE_FALSE(romm::isGameCompletedOnDisk(g, cfg));
}

TEST_CASE("Legacy single-file downloads without temp state still count as complete") {
    TempDownloadDir dir;
    romm::Config cfg;
    cfg.downloadDir = dir.root.string();
    romm::Game g;
    g.id = "77";
    g.title = "Some Game";
    g.platformSlug = "switch";
    touch(dir.root / "switch" / "77.nsp");
    REQUIRE(romm::isGameCompletedOnDisk(g, cfg));
}

TEST_CASE("Manifest keeps the display title and reads older manifests without one") {
    romm::Manifest m;
    m.rommId = "5243";
    m.fileId = "598364";
    m.fsName = "Fear Effect (USA) (Disc 2).chd";
    m.title = "Fear Effect";
    m.url = "https://romm.example/api/roms/598364/files/content/disc2.chd";
    m.totalSize = 10;
    m.partSize = 10;
    m.parts.push_back({0, 10, "", false});

    romm::Manifest back;
    std::string err;
    REQUIRE(romm::manifestFromJson(romm::manifestToJson(m), back, err));
    REQUIRE(back.title == "Fear Effect");

    m.validator = "etag:\"6a2c8c2c-5ded1aa\"";
    REQUIRE(romm::manifestFromJson(romm::manifestToJson(m), back, err));
    REQUIRE(back.validator == m.validator);
    m.validator.clear();

    m.title.clear();
    REQUIRE(romm::manifestToJson(m).find("\"title\"") == std::string::npos);
    REQUIRE(romm::manifestFromJson(romm::manifestToJson(m), back, err));
    REQUIRE(back.title.empty());
}

TEST_CASE("Output names keep their extension and stay distinct") {
    // Redump track names are often longer than 80 characters and differ only near the end.
    const std::string base = "Fushigi no Dungeon - Furai no Shiren - Mysterious Dungeon of the Long Road (Japan)";
    const std::string t1 = romm::sanitizeRelativePath(base + " (Track 01).bin");
    const std::string t2 = romm::sanitizeRelativePath(base + " (Track 02).bin");
    REQUIRE(t1 == base + " (Track 01).bin");
    REQUIRE(t1 != t2);

    // An over-long name is shortened from the stem, never the extension.
    const std::string longName = romm::sanitizeRelativePath(std::string(300, 'x') + ".nsp");
    REQUIRE(longName.size() <= 160);
    REQUIRE(longName.substr(longName.size() - 4) == ".nsp");

    // Non-ASCII names survive instead of collapsing to ".bin".
    REQUIRE(romm::sanitizeRelativePath("\xE3\x83\x87\xE3\x82\xA3\xE3\x82\xB9\xE3\x82\xAF"
                                       "1.bin") == "\xE3\x83\x87\xE3\x82\xA3\xE3\x82\xB9\xE3\x82\xAF"
                                                   "1.bin");

    // Shortening never splits a UTF-8 character.
    std::string kana;
    for (int i = 0; i < 100; ++i) {
        kana += "\xE3\x81\x82"; // one 3-byte character
    }
    const std::string cut = romm::sanitizeRelativePath(kana + ".bin");
    REQUIRE(cut.substr(cut.size() - 4) == ".bin");
    REQUIRE((cut.size() - 4) % 3 == 0);

    // Dot-only segments and separators are still dropped.
    REQUIRE(romm::sanitizeRelativePath("a/../b/./c:d.bin") == "a/b/cd.bin");
    REQUIRE(romm::sanitizeRelativePath("/.../x.bin") == "x.bin");
}

TEST_CASE("Settings from older releases move to the config folder without overwriting") {
    TempDownloadDir dir;
    const fs::path oldDir = dir.root / "switch" / "romm_switch_client";
    const fs::path newDir = dir.root / "config" / "romm_switch_client";
    const fs::path oldest = dir.root / "switch" / "SwitchRomM" / "platform_prefs.json";
    touch(oldDir / ".env");
    touch(oldDir / "auth.json");
    touch(oldDir / "queue_state.json");
    touch(oldDir / "app_update" / "romm-switch-client.nro.new");
    touch(oldest);
    touch(oldDir / "romm-switch-client.nro"); // the app itself stays where it is
    fs::create_directories(newDir);
    std::ofstream(newDir / "auth.json") << "newer";

    REQUIRE(romm::migrateAppData(oldDir.string(), newDir.string(), oldest.string()) == 4);
    REQUIRE(fs::exists(newDir / ".env"));
    REQUIRE(fs::exists(newDir / "queue_state.json"));
    REQUIRE(fs::exists(newDir / "app_update" / "romm-switch-client.nro.new"));
    REQUIRE(fs::exists(newDir / "platform_prefs.json"));
    REQUIRE(fs::exists(oldDir / "romm-switch-client.nro"));
    // An existing file in the new folder wins; the old one is left alone.
    std::ifstream kept(newDir / "auth.json");
    std::string content;
    kept >> content;
    REQUIRE(content == "newer");
    REQUIRE(fs::exists(oldDir / "auth.json"));

    // Nothing left to move on the next launch.
    REQUIRE(romm::migrateAppData(oldDir.string(), newDir.string(), oldest.string()) == 0);
}
