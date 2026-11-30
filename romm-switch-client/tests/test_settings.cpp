#include "catch.hpp"

#include "romm/json.hpp"
#include "romm/planner.hpp"
#include "romm/settings.hpp"

#include <filesystem>
#include <fstream>
#include <random>

namespace {

namespace fs = std::filesystem;

struct TempConfig {
    fs::path path;

    explicit TempConfig(const std::string& contents) {
        path = fs::temp_directory_path() / ("romm_settings_" + std::to_string(std::random_device{}()));
        fs::create_directories(path);
        if (!contents.empty()) {
            std::ofstream(path / "config.json", std::ios::binary) << contents;
        }
    }

    ~TempConfig() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    std::string json() const { return (path / "config.json").string(); }
};

const romm::SettingRow& rowFor(const std::vector<romm::SettingRow>& rows, romm::SettingId id) {
    for (const auto& row : rows) {
        if (row.id == id) {
            return row;
        }
    }
    FAIL("setting missing");
    return rows.front();
}

} // namespace

TEST_CASE("settings step through their values and wrap") {
    romm::Config cfg;
    REQUIRE(romm::stepSetting(cfg, romm::SettingId::SwapAB, 1));
    REQUIRE(cfg.swapAB);

    REQUIRE(cfg.downloadMode.empty());
    romm::stepSetting(cfg, romm::SettingId::DownloadMode, 1);
    REQUIRE(cfg.downloadMode == "single_best");
    romm::stepSetting(cfg, romm::SettingId::DownloadMode, -1);
    romm::stepSetting(cfg, romm::SettingId::DownloadMode, -1);
    REQUIRE(cfg.downloadMode == "all_files"); // wrapped backwards past "per platform"

    REQUIRE(cfg.burnInMinutes == 3);
    romm::stepSetting(cfg, romm::SettingId::BurnInDelay, 1);
    REQUIRE(cfg.burnInMinutes == 10);
    romm::stepSetting(cfg, romm::SettingId::BurnInDelay, 1);
    REQUIRE(cfg.burnInMinutes == 0);

    romm::stepSetting(cfg, romm::SettingId::LogLevel, 1);
    REQUIRE(cfg.logLevel == "debug");

    REQUIRE_FALSE(romm::stepSetting(cfg, romm::SettingId::DownloadFolder, 1)); // typed, not stepped
}

TEST_CASE("setting rows show the current values") {
    romm::Config cfg;
    cfg.burnInMinutes = 0;
    cfg.downloadMode = "bundle_best";
    const auto rows = romm::settingRows(cfg);
    REQUIRE(rowFor(rows, romm::SettingId::BurnInDelay).value == "Never");
    REQUIRE(rowFor(rows, romm::SettingId::DownloadMode).value == "Bundle");
    REQUIRE(rowFor(rows, romm::SettingId::SpeedTest).value == "No URL set");
    REQUIRE(rowFor(rows, romm::SettingId::SwapAB).group == "Controls");
}

TEST_CASE("saving settings keeps the rest of config.json and reads back") {
    TempConfig dir(
        R"({"schema_version":1,"server_url":"https://romm.example","api_token":"secret","log_level":"info"})");
    romm::Config cfg;
    std::string err;
    REQUIRE(romm::loadConfig(cfg, err, nullptr, (dir.path / ".env").string(), dir.json()));
    cfg.swapAB = true;
    cfg.burnInMinutes = 10;
    cfg.downloadMode = "all_files";
    cfg.logLevel = "debug";
    REQUIRE(romm::saveSettings(cfg, err, dir.json()));

    romm::Config again;
    REQUIRE(romm::loadConfig(again, err, nullptr, (dir.path / ".env").string(), dir.json()));
    REQUIRE(again.serverUrl == "https://romm.example");
    REQUIRE(again.apiToken == "secret");
    REQUIRE(again.swapAB);
    REQUIRE(again.burnInMinutes == 10);
    REQUIRE(again.downloadMode == "all_files");
    REQUIRE(again.logLevel == "debug");
}

TEST_CASE("saving settings leaves a broken config.json alone") {
    TempConfig dir("{not json");
    romm::Config cfg;
    std::string err;
    REQUIRE_FALSE(romm::saveSettings(cfg, err, dir.json()));
    REQUIRE_FALSE(err.empty());
    std::ifstream in(dir.json());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(text == "{not json");
}

TEST_CASE("the download mode setting overrides every platform's rule") {
    romm::Game game;
    game.id = "1";
    game.platformSlug = "switch"; // single_best in the default rules
    const auto prefs = romm::defaultPlatformPrefs();
    REQUIRE(romm::buildBundleFromGame(game, prefs).mode == "single_best");
    REQUIRE(romm::buildBundleFromGame(game, prefs, "all_files").mode == "all_files");
}
