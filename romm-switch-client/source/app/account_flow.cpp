#include "romm/app/account_flow.hpp"

#include "romm/app/app.hpp"
#include "romm/app/software_keyboard.hpp"
#include "romm/logger.hpp"
#include "romm/server_url.hpp"

namespace romm {

namespace {

constexpr size_t kAccountTextMaxBytes = 512;

bool pairingInProgress(const AccountController& account) {
    const auto phase = account.snapshot().phase;
    return phase == AccountSnapshot::Phase::Starting || phase == AccountSnapshot::Phase::Waiting ||
           phase == AccountSnapshot::Phase::Exchanging;
}

// Pairing needs a server; ask for one the first time.
bool ensureServerUrl(App& app) {
    if (!app.config.serverUrl.empty()) {
        return true;
    }
    std::string url;
    if (!promptForText("RomM server", "Enter your RomM URL (https://...)", url, kAccountTextMaxBytes)) {
        return false;
    }
    if (!normalizeServerUrl(url, app.config.serverUrl)) {
        app.account.showError("Enter a valid RomM server URL.");
        return false;
    }
    return true;
}

void pairWithCode(App& app) {
    std::string code;
    if (promptForText("Token pairing code",
                      "Create a dedicated SwitchRomM token in RomM, then enter its 8-digit pairing code", code,
                      kAccountTextMaxBytes)) {
        app.account.exchange(app.config.serverUrl, code, app.nowMs);
    }
}

void signOut(App& app) {
    std::string error;
    if (!app.account.forget(app.config, error)) {
        app.account.showError(error);
        return;
    }
    app.session.replace(app.config);
    ++app.browser.platformGeneration; // ignore a platform list still on its way
    forgetLoadedRoms(app);
    app.status.platforms.clear();
}

void changeServer(App& app) {
    // Queued items belong to the current server's library.
    if (!app.status.downloadQueue.empty()) {
        app.account.showError("Clear the pending download queue before changing servers.");
        return;
    }
    std::string url = app.config.serverUrl;
    if (!promptForText("RomM server", "Enter the server URL (https://...)", url, kAccountTextMaxBytes)) {
        return;
    }
    std::string normalized;
    if (!normalizeServerUrl(url, normalized)) {
        app.account.showError("Enter a valid RomM server URL.");
        return;
    }
    if (normalized == app.config.serverUrl) {
        return;
    }
    std::string error;
    if (!app.account.selectServer(app.config, normalized, error)) {
        app.account.showError(error);
        return;
    }
    app.session.replace(app.config);
    forgetLoadedRoms(app);
    app.status.platforms.clear();
}

void useNewCredential(App& app, const DeviceCredential& credential) {
    Config& config = app.config;
    config.serverUrl = credential.serverUrl;
    config.apiToken = credential.accessToken;
    config.username.clear();
    config.password.clear();
    app.session.replace(config);
    forgetLoadedRoms(app);
    app.browser.remoteSearch.games.clear();
    app.browser.remoteSearch.active = false;
    if (!app.storageInitialized) {
        loadLocalStorage(app); // first pairing on a fresh install
    }
    app.status.currentView = Status::View::PLATFORMS;
    requestPlatformList(app);
}

} // namespace

void updateAccount(App& app) {
    app.account.tick(app.nowMs);
    if (auto credential = app.account.takeCredential()) {
        useNewCredential(app, *credential);
    }
}

void handleAccountAction(App& app, Action action) {
    switch (action) {
        case Action::Select: // A: pair in the browser
            if (!pairingInProgress(app.account) && ensureServerUrl(app)) {
                app.account.begin(app.config.serverUrl, app.nowMs);
            }
            break;
        case Action::OpenQueue: // Y: enter a token pairing code
            if (!pairingInProgress(app.account) && ensureServerUrl(app)) {
                pairWithCode(app);
            }
            break;
        case Action::StartDownload: // X
            signOut(app);
            break;
        case Action::OpenUpdater: // L
            changeServer(app);
            break;
        case Action::Back:
            app.account.cancel();
            if (!app.status.platforms.empty()) {
                app.status.currentView = Status::View::PLATFORMS;
            }
            break;
        default:
            break;
    }
}

void openAccountView(App& app) {
    abandonLibraryRequests(app);
    abandonServerProbe(app);
    app.status.netBusy = false;
    app.status.netBusyWhat.clear();
    app.status.currentView = Status::View::ACCOUNT;
    app.viewChangedThisFrame = true;
}

} // namespace romm
