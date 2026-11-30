#pragma once

#include <string>

namespace romm {

// Where the app keeps its files on the SD card. Settings and state live under /config/<app>/,
// the layout current Switch homebrew uses; the .nro itself stays in /switch/<app>/. Every path the
// app reads or writes is defined here, so the layout is written down once.
#define ROMM_APP_DATA_DIR "sdmc:/config/romm_switch_client"

constexpr const char* kAppDataDir = ROMM_APP_DATA_DIR;
constexpr const char* kEnvConfigPath = ROMM_APP_DATA_DIR "/.env";
constexpr const char* kJsonConfigPath = ROMM_APP_DATA_DIR "/config.json";
constexpr const char* kAccountPath = ROMM_APP_DATA_DIR "/auth.json";
constexpr const char* kQueueStatePath = ROMM_APP_DATA_DIR "/queue_state.json";
constexpr const char* kUpdatePendingPath = ROMM_APP_DATA_DIR "/update_pending.txt";
constexpr const char* kPlatformPrefsPathSd = ROMM_APP_DATA_DIR "/platform_prefs.json";
constexpr const char* kLogPath = ROMM_APP_DATA_DIR "/log.txt";
constexpr const char* kDefaultUpdateDir = ROMM_APP_DATA_DIR "/app_update";
constexpr const char* kSaveSyncStatePath = ROMM_APP_DATA_DIR "/save_sync.json";
constexpr const char* kSaveBackupsDir = ROMM_APP_DATA_DIR "/save_backups";
constexpr const char* kRetroArchConfigPath = "sdmc:/retroarch/retroarch.cfg";

#undef ROMM_APP_DATA_DIR

// The installed app, used when the launcher does not report where the .nro is.
constexpr const char* kDefaultNroPath = "sdmc:/switch/romm_switch_client/romm-switch-client.nro";

// Releases up to 0.3.0 kept settings beside the .nro, and the earliest ones read platform
// preferences from a SwitchRomM folder.
constexpr const char* kLegacyAppDataDir = "sdmc:/switch/romm_switch_client";
constexpr const char* kOldestPlatformPrefsPath = "sdmc:/switch/SwitchRomM/platform_prefs.json";

// Move settings and state left by older releases into `toDir`. A file already present there is
// never overwritten, so this is safe on every launch. Returns how many files were moved.
int migrateAppData(const std::string& fromDir = kLegacyAppDataDir, const std::string& toDir = kAppDataDir,
                   const std::string& oldestPrefsPath = kOldestPlatformPrefsPath);

} // namespace romm
