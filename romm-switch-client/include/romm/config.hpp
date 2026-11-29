#pragma once

#include "romm/errors.hpp"
#include <string>

namespace romm {

// SD-card override for the bundled platform preferences, beside the app's other files. Releases up to
// 0.3.0 read it from the legacy folder, which is still used when only that copy exists.
constexpr const char* kPlatformPrefsPathSd = "sdmc:/switch/romm_switch_client/platform_prefs.json";
constexpr const char* kLegacyPlatformPrefsPathSd = "sdmc:/switch/SwitchRomM/platform_prefs.json";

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
    // Optional URL to fetch ~10MB for a quick throughput estimate; blank to skip.
    std::string speedTestUrl;
    // Platform prefs source selection
    std::string platformPrefsMode{"auto"}; // auto | sd | romfs
    std::string platformPrefsPathSd{kPlatformPrefsPathSd};
    std::string platformPrefsPathRomfs{"romfs:/platform_prefs.json"};
};

bool loadConfig(Config& outCfg, std::string& outError, ErrorInfo* outInfo = nullptr);

#ifdef UNIT_TEST
// Test helper: parse .env-style content from an in-memory string.
bool parseEnvString(const std::string& contents, Config& outCfg, std::string& outError, ErrorInfo* outInfo = nullptr);
// Test helper: parse config.json-style content from an in-memory string.
bool parseJsonString(const std::string& contents, Config& outCfg, std::string& outError, ErrorInfo* outInfo = nullptr);
#endif

} // namespace romm
