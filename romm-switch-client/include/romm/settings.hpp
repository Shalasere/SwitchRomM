#pragma once

// The Settings screen's rows: what each shows and how a press changes it. Pure functions of Config,
// so the host tests cover them; the app applies and saves the result (source/app/settings_flow.cpp).

#include "romm/config.hpp"

#include <string>
#include <vector>

namespace romm {

enum class SettingId {
    SwapAB,
    Fat32Split,
    DownloadFolder,
    DownloadMode,
    BurnInDelay,
    LogLevel,
    SpeedTest,
    SaveSync,
    SaveSyncConflict,
    SyncAllSaves,
};

struct SettingRow {
    SettingId id;
    std::string group; // section heading shown above the first row of each group
    std::string label;
    std::string value;
    std::string note; // shown under the list for the selected row
};

std::vector<SettingRow> settingRows(const Config& cfg);

// Move a setting to its next (+1) or previous (-1) value. False for the download folder (typed in)
// and "Sync all saves" (an action, not a value).
bool stepSetting(Config& cfg, SettingId id, int direction);

// "One best file" and so on, for a download_mode value ("" is "Per platform").
std::string downloadModeLabel(const std::string& mode);

} // namespace romm
