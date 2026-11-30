#include "romm/app/app.hpp"

#include "romm/app/account_flow.hpp"
#include "romm/app/startup.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/platform_prefs.hpp"
#include "romm/speed_test.hpp"

#include <SDL2/SDL.h>

namespace romm {

namespace {

constexpr uint64_t kSpeedTestBytes = 40ULL * 1024ULL * 1024ULL;
constexpr int kEarlyFramesLogged = 5;
constexpr uint64_t kIdleBeforeBurnInMs = 3ULL * 60ULL * 1000ULL;

// The speed shown in the header uses negative values for a test that is running or failed.
constexpr double kSpeedTestPending = -1.0;
constexpr double kSpeedTestFailed = -2.0;

void startSpeedTest(App& app) {
    if (app.config.speedTestUrl.empty()) {
        return;
    }
    app.downloads.setSpeed(kSpeedTestPending);
    app.speedTest = std::thread([config = app.config, &app]() {
        std::string err;
        double mbps = 0.0;
        if (runSpeedTest(config, kSpeedTestBytes, mbps, err, &app.shuttingDown)) {
            app.downloads.setSpeed(mbps);
            logLine("Startup speed test: " + std::to_string(mbps) + " MB/s");
        } else {
            app.downloads.setSpeed(kSpeedTestFailed);
            logLine("Startup speed test failed: " + err);
        }
    });
}

void logConfigSummary(const Config& config) {
    logLine("Config loaded.");
    logLine(" server_url=" + config.serverUrl);
    logLine(" download_dir=" + config.downloadDir);
    logLine(std::string(" fat32_safe=") + (config.fat32Safe ? "true" : "false"));
}

} // namespace

void startBackgroundWorkers(App& app) {
    startRomBrowserWorkers(app.browser);
    startEnrichWorker(app.enrichment);
    startDiagnosticsWorker(app.serverProbe);
    startUpdaterWorkers(app.updater);
}

void loadConfiguration(App& app) {
    std::string configError;
    ErrorInfo configErrorInfo;
    const bool configReady = loadConfig(app.config, configError, &configErrorInfo);
    std::string accountError;
    app.account.restore(app.config, accountError);
    app.session.replace(app.config);

    Status& status = app.status;
    if (!configReady && app.config.serverUrl.empty()) {
        // Fresh install: pair first. Storage loads once a server is known.
        std::lock_guard<std::mutex> lock(status.mutex);
        status.currentView = Status::View::ACCOUNT;
        status.platformPrefs = defaultPlatformPrefs();
        return;
    }

    setLogLevelFromString(app.config.logLevel);
    logConfigSummary(app.config);
    loadStagedUpdateState(app);
    loadLocalStorage(app);
    startSpeedTest(app);
    if (app.account.snapshot().signedIn || (configReady && !app.account.explicitlySignedOut())) {
        requestPlatformList(app);
    } else {
        status.currentView = Status::View::ACCOUNT;
    }
}

void loadLocalStorage(App& app) {
    const Config& config = app.config;
    Status& status = app.status;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.platformPrefs = defaultPlatformPrefs();
    }
    std::string prefsError;
    PlatformPrefs prefs;
    if (loadPlatformPrefs(config.platformPrefsMode, config.platformPrefsPathSd, config.platformPrefsPathRomfs, prefs,
                          prefsError)) {
        logLine("Platform prefs loaded (mode=" + config.platformPrefsMode + ")");
        std::lock_guard<std::mutex> lock(status.mutex);
        status.platformPrefs = prefs;
    } else if (!prefsError.empty()) {
        logLine("Platform prefs load failed: " + prefsError);
    }
    ensureDirectory(config.downloadDir);

    app.downloads.loadSaved(config);
    app.storageInitialized = true;
}

void pollBackgroundJobs(App& app) {
    pollPlatformList(app);
    // A download worker that finished is joined here so a new run can start.
    app.downloads.reapIfDone();
    pollRomFetch(app);
    pollRemoteSearch(app);
    pollServerProbe(app);
    pollUpdater(app);
    refreshVisibleRomsIfStale(app);
    pollEnrichedRom(app);
}

void keepAwakeWhileDownloading(App& app) {
    const bool downloading = app.downloads.running();
    if (downloading != app.keepingAwake) {
        setKeepAwake(downloading);
        app.keepingAwake = downloading;
    }
}

void startBurnInWhenIdle(App& app) {
    if (app.nowMs - app.lastInputMs < kIdleBeforeBurnInMs) {
        return;
    }
    std::lock_guard<std::mutex> lock(app.status.mutex);
    if (app.status.currentView == Status::View::DOWNLOADING && !app.status.burnInMode) {
        app.status.burnInMode = true;
        app.burnInStartedWhenIdle = true;
        logLine("No input for a while; burn-in prevention screen enabled.");
    }
}

void logEarlyFrame(App& app) {
    int& frame = app.render.frameCounter;
    if (frame < kEarlyFramesLogged) {
        const std::string sdlError = SDL_GetError();
        if (!sdlError.empty()) {
            logDebug("SDL error: " + sdlError, "SDL");
            SDL_ClearError();
        }
        const Status& status = app.status;
        logDebug("Frame " + std::to_string(frame) + " view=" + std::to_string(static_cast<int>(status.currentView)) +
                     " selP=" + std::to_string(status.selectedPlatformIndex) + " selR=" +
                     std::to_string(status.selectedRomIndex) + " plats=" + std::to_string(status.platforms.size()) +
                     " roms=" + std::to_string(status.roms.size()),
                 "UI");
    }
    frame++;
}

void stopApp(App& app) {
    logLine("Exiting main loop. running=" + std::to_string(app.running));
    app.shuttingDown.store(true);
    app.downloads.stop();
    // Saving an empty queue deletes the saved one, so only save a queue that was loaded.
    if (app.storageInitialized) {
        app.downloads.persist();
    }
    if (app.speedTest.joinable()) {
        app.speedTest.join();
    }
    app.account.shutdown();
    stopRomBrowserWorkers(app.browser);
    app.enrichment.jobs.stop();
    app.serverProbe.stop();
    // The updater's HTTP requests must finish before the network services stop.
    stopUpdaterWorkers(app.updater);
}

} // namespace romm
