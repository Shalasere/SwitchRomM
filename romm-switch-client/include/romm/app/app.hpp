#pragma once

#include "romm/account.hpp"
#include "romm/app/diagnostics.hpp"
#include "romm/app/download_queue.hpp"
#include "romm/app/input_router.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/app/save_sync_flow.hpp"
#include "romm/app/updater_flow.hpp"
#include "romm/config.hpp"
#include "romm/download_manager.hpp"
#include "romm/session.hpp"
#include "romm/status.hpp"
#include "romm/ui/render.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

namespace romm {

// Everything the main loop owns. Each area of the app keeps its own state in a member here and
// its logic in a matching source/app/*.cpp file; those functions take the App so they can update
// the shared Status, Config, account and downloads together, as the UI thread is their only caller.
struct App {
    // The UI thread's configuration. Pairing and server changes write it, then publish a copy
    // to `session`, which is what background jobs read.
    Config config;
    SessionConfig session;
    AccountController account;
    Status status;
    DownloadManager downloads;
    ui::RenderState render;

    RomBrowser browser;
    QueueEnrichment enrichment;
    ServerProbeWorker serverProbe;
    Updater updater;
    SaveSyncWorker saveSync;
    HeldScroll heldScroll;
    std::thread speedTest;                 // optional startup throughput test; joined at shutdown
    std::atomic<bool> shuttingDown{false}; // cancels in-flight work that would delay exit

    bool running{true};
    // Download folder, platform preferences, manifests and the saved queue have been loaded.
    bool storageInitialized{false};
    // Set when input or a finished job switched views, so the new view is drawn before any more
    // input is handled.
    bool viewChangedThisFrame{false};
    // Auto-sleep and dimming are paused, which is done only while downloads run.
    bool keepingAwake{false};
    // When the last button was pressed, and whether the burn-in screen came on by itself (then
    // any button just wakes the display).
    uint64_t lastInputMs{0};
    bool burnInStartedWhenIdle{false};
    // Milliseconds since boot, sampled once per frame (drives pairing timeouts).
    uint64_t nowMs{0};
};

// Start the background workers each area uses.
void startBackgroundWorkers(App& app);

// Read the config and saved account. With a server configured, load local storage, start the
// optional speed test and fetch the platform list; otherwise start on the ACCOUNT view.
void loadConfiguration(App& app);

// Platform preferences, download manifests and the saved queue from the SD card.
void loadLocalStorage(App& app);

// Apply whatever background jobs finished since the last frame.
void pollBackgroundJobs(App& app);

// Pause auto-sleep and screen dimming while downloads run, and restore them when they stop, so an
// idle app lets the console sleep like any other.
void keepAwakeWhileDownloading(App& app);

// Like a screensaver: the downloading screen switches to the burn-in screen after a few minutes
// without input, since the display stays on while downloads run.
void startBurnInWhenIdle(App& app);

// Debug log of the first few frames, to help diagnose a crash right after launch.
void logEarlyFrame(App& app);

// Stop downloads and every worker, and save the queue. Rendering is torn down separately.
void stopApp(App& app);

} // namespace romm
