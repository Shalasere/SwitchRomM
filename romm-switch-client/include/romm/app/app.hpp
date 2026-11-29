#pragma once

#include "romm/account.hpp"
#include "romm/app/diagnostics.hpp"
#include "romm/app/download_queue.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/app/updater_flow.hpp"
#include "romm/config.hpp"
#include "romm/session.hpp"
#include "romm/status.hpp"
#include "romm/ui/render.hpp"

#include <cstdint>

namespace romm {

// Everything the main loop owns. Each area of the app keeps its own state in a member here and
// its logic in a matching source/app/*.cpp file; those functions take the App so they can update
// the shared Status, Config and account together, as the UI thread is their only caller.
struct App {
    // The UI thread's configuration. Pairing and server changes write it, then publish a copy
    // to `session`, which is what background jobs read.
    Config config;
    SessionConfig session;
    AccountController account;
    Status status;
    ui::RenderState render;

    RomBrowser browser;
    QueueEnrichment enrichment;
    ServerProbeWorker serverProbe;
    Updater updater;

    bool running{true};
    // Download folder, platform preferences, manifests and the saved queue have been loaded.
    bool storageInitialized{false};
    // Set when input or a finished job switched views, so the new view is drawn before any more
    // input is handled.
    bool viewChangedThisFrame{false};
    // Milliseconds since boot, sampled once per frame (drives pairing timeouts).
    uint64_t nowMs{0};
};

} // namespace romm
