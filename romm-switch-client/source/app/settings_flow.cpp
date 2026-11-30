#include "romm/app/settings_flow.hpp"

#include "romm/app/app.hpp"
#include "romm/app/software_keyboard.hpp"
#include "romm/logger.hpp"
#include "romm/settings.hpp"

#include <algorithm>

namespace romm {

namespace {

constexpr size_t kFolderMaxBytes = 200;

// Apply a changed configuration now, publish it to background jobs, and save it.
void commitSettings(App& app, Config next, const std::string& what) {
    app.config = std::move(next);
    setLogLevelFromString(app.config.logLevel);
    app.session.replace(app.config);
    std::string error;
    if (saveSettings(app.config, error)) {
        app.status.settingsMessage = what + " saved.";
        logLine("Settings: " + what + " saved.");
    } else {
        app.status.settingsMessage = "Not saved: " + error;
        logWarn("Settings: " + error);
    }
}

bool editDownloadFolder(App& app) {
    std::string folder = app.config.downloadDir;
    if (!promptForText("Download folder", "Folder on the SD card, starting with sdmc:/", folder, kFolderMaxBytes)) {
        return false;
    }
    while (!folder.empty() && folder.back() == '/') {
        folder.pop_back();
    }
    if (folder.rfind("sdmc:/", 0) != 0 || folder.size() <= 6) {
        app.status.settingsMessage = "The folder must start with sdmc:/";
        return true;
    }
    Config next = app.config;
    next.downloadDir = folder;
    commitSettings(app, std::move(next), "Download folder (used after a restart)");
    return true;
}

void changeSelected(App& app, int direction) {
    const auto rows = settingRows(app.config);
    const int index = std::clamp(app.status.selectedSettingIndex, 0, static_cast<int>(rows.size()) - 1);
    const SettingRow& row = rows[static_cast<size_t>(index)];
    if (row.id == SettingId::DownloadFolder) {
        editDownloadFolder(app);
        return;
    }
    if (row.id == SettingId::SyncAllSaves) {
        if (direction > 0) {
            syncAllSaves(app);
        }
        return;
    }
    if (row.id == SettingId::SpeedTest && app.config.speedTestUrl.empty()) {
        app.status.settingsMessage = "Set speed_test_url in config.json to use the speed test.";
        return;
    }
    Config next = app.config;
    if (!stepSetting(next, row.id, direction)) {
        return;
    }
    const bool turnedOnSaveSync = row.id == SettingId::SaveSync && next.saveSync;
    app.account.setSaveAccess(next.saveSync);
    commitSettings(app, std::move(next), row.label);
    if (turnedOnSaveSync) {
        app.status.settingsMessage += " Pair again (Minus, then A) so RomM grants save access.";
    }
}

} // namespace

void openSettings(App& app) {
    Status& status = app.status;
    status.prevSettingsView = status.currentView;
    status.currentView = Status::View::SETTINGS;
    status.selectedSettingIndex = 0;
    status.settingsMessage.clear();
    app.viewChangedThisFrame = true;
    logLine("Opened SETTINGS view.");
}

void moveSettingsCursor(App& app, int delta) {
    const int count = static_cast<int>(settingRows(app.config).size());
    app.status.selectedSettingIndex = std::clamp(app.status.selectedSettingIndex + delta, 0, count - 1);
}

bool onSettingsAction(App& app, Action action) {
    switch (action) {
        case Action::Select:
        case Action::Right:
            changeSelected(app, 1);
            return true;
        case Action::Left:
            changeSelected(app, -1);
            return true;
        case Action::Back:
            app.status.currentView = app.status.prevSettingsView;
            app.viewChangedThisFrame = true;
            return true;
        default:
            return false;
    }
}

} // namespace romm
