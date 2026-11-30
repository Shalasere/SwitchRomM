#pragma once

#include "romm/paths.hpp"
#include "romm/errors.hpp"
#include <string>

namespace romm {

struct Config {
    // Parsed config schema version (JSON); .env paths default to current behavior.
    int schemaVersion{1};
    // Base RomM server URL (HTTP or HTTPS)
    std::string serverUrl;
    // Optional bearer token (takes precedence over Basic credentials)
    std::string apiToken;
    // Optional Basic auth credentials
    std::string username;
    std::string password;
    // Platform slug (optional; UI drives selection when empty)
    std::string platform{""};
    // Destination directory on SD for downloads (platform/rom subfolders created automatically)
    std::string downloadDir{"sdmc:/romm_cache"};
    // HTTP timeout (seconds) for network calls
    int httpTimeoutSeconds{30};
    // FAT32-safe split flag
    bool fat32Safe{true}; // split files over 4 GiB into DBI-style parts; FAT32 cannot hold them
    // Logging verbosity (debug, info, warn, error)
    std::string logLevel{"info"};
    // Optional URL to fetch about 40 MB from at startup for a throughput estimate; blank to skip.
    std::string speedTestUrl;
    // Platform prefs source selection
    std::string platformPrefsMode{"auto"}; // auto | sd | romfs
    std::string platformPrefsPathSd{kPlatformPrefsPathSd};
    std::string platformPrefsPathRomfs{"romfs:/platform_prefs.json"};

    // Settings the console's Settings screen changes (and saveSettings writes back).
    bool swapAB{false};          // confirm on B and go back on A
    std::string downloadMode;    // "" follows platform_prefs.json; else single_best, bundle_best or all_files
    int burnInMinutes{3};        // idle minutes before the burn-in screen while downloading; 0 = never
    bool speedTestOnStart{true}; // run the speed test at launch when speed_test_url is set

    // Save sync (experimental, off by default).
    bool saveSync{false};
    std::string saveSyncConflict{"ask"}; // ask | newest | server | console
    std::string retroarchSavesDir;       // "" reads sdmc:/retroarch/retroarch.cfg
    int saveVersionsKept{10};            // RomM keeps this many uploads of each save

    // The paired device's id (from auth.json, not config.json); sent with save requests so RomM can
    // tell this console's syncs apart.
    std::string deviceId;
};

// Write the Settings screen's values into config.json, keeping every other key the file has.
// False with `outError` set if the existing file cannot be read as JSON (it is then left alone).
bool saveSettings(const Config& cfg, std::string& outError, const std::string& jsonPath = kJsonConfigPath);

// Read config.json into `outCfg`, which supplies the defaults, and validate the result. A .env
// left by an older release is first folded into config.json (config.json wins on shared keys) and
// renamed .env.migrated. The paths default to the app's folder on the SD card.
bool loadConfig(Config& outCfg, std::string& outError, ErrorInfo* outInfo = nullptr,
                const std::string& envPath = kEnvConfigPath, const std::string& jsonPath = kJsonConfigPath);

} // namespace romm
