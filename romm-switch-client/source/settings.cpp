#include "romm/settings.hpp"

#include <algorithm>
#include <array>

namespace romm {

namespace {

constexpr std::array<const char*, 4> kDownloadModes{"", "single_best", "bundle_best", "all_files"};
constexpr std::array<int, 4> kBurnInMinutes{0, 1, 3, 10};
constexpr std::array<const char*, 4> kLogLevels{"info", "debug", "warn", "error"};

// The next entry after `current` in `values` (wrapping), or the first if `current` is not listed.
template <typename T, size_t N, typename V>
T stepThrough(const std::array<T, N>& values, const V& current, int direction) {
    auto it = std::find_if(values.begin(), values.end(), [&](const T& v) { return V(v) == current; });
    if (it == values.end()) {
        return values.front();
    }
    const size_t index = static_cast<size_t>(it - values.begin());
    return values[(index + N + (direction < 0 ? N - 1 : 1)) % N];
}

const char* onOff(bool value) {
    return value ? "On" : "Off";
}

} // namespace

std::string downloadModeLabel(const std::string& mode) {
    if (mode == "single_best") {
        return "One best file";
    }
    if (mode == "bundle_best") {
        return "Bundle";
    }
    if (mode == "all_files") {
        return "All files";
    }
    return "Per platform";
}

std::vector<SettingRow> settingRows(const Config& cfg) {
    const std::string burnIn =
        cfg.burnInMinutes <= 0 ? std::string("Never") : std::to_string(cfg.burnInMinutes) + " min";
    std::vector<SettingRow> rows{
        {SettingId::SwapAB, "Controls", "Swap A and B", onOff(cfg.swapAB),
         "On: B confirms and A goes back. Takes effect at once."},
        {SettingId::Fat32Split, "Downloads", "Split files over 4 GB", onOff(cfg.fat32Safe),
         "Needed on FAT32 cards; DBI installs the split folders. Turn off on exFAT."},
        {SettingId::DownloadFolder, "Downloads", "Download folder", cfg.downloadDir,
         "A edits the path. Takes effect after the app restarts."},
        {SettingId::DownloadMode, "Downloads", "Files to download", downloadModeLabel(cfg.downloadMode),
         "Per platform follows platform_prefs.json. The others apply to every platform."},
        {SettingId::BurnInDelay, "Screen and logging", "Burn-in screen after", burnIn,
         "While downloading, blank the screen after this long without input."},
        {SettingId::LogLevel, "Screen and logging", "Log level", cfg.logLevel,
         "debug logs much more; keep info for normal use."},
        {SettingId::SpeedTest, "Screen and logging", "Speed test at launch",
         cfg.speedTestUrl.empty() ? std::string("No URL set") : onOff(cfg.speedTestOnStart),
         "Needs speed_test_url in config.json. Takes effect at the next launch."},
    };
    return rows;
}

bool stepSetting(Config& cfg, SettingId id, int direction) {
    switch (id) {
        case SettingId::SwapAB:
            cfg.swapAB = !cfg.swapAB;
            return true;
        case SettingId::Fat32Split:
            cfg.fat32Safe = !cfg.fat32Safe;
            return true;
        case SettingId::DownloadMode:
            cfg.downloadMode = stepThrough(kDownloadModes, cfg.downloadMode, direction);
            return true;
        case SettingId::BurnInDelay:
            cfg.burnInMinutes = stepThrough(kBurnInMinutes, cfg.burnInMinutes, direction);
            return true;
        case SettingId::LogLevel:
            cfg.logLevel = stepThrough(kLogLevels, cfg.logLevel, direction);
            return true;
        case SettingId::SpeedTest:
            cfg.speedTestOnStart = !cfg.speedTestOnStart;
            return true;
        case SettingId::DownloadFolder:
            return false;
    }
    return false;
}

} // namespace romm
