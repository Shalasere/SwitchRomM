#include <switch.h>
// libnx declares nxlinkStdio() in switch/runtime/nxlink.h (already pulled in by switch.h).
#if __has_include(<switch/runtime/nxlink.h>)
#include <switch/runtime/nxlink.h>
#define HAS_NXLINK 1
#else
#define HAS_NXLINK 0
#endif
#include <SDL2/SDL.h>
#include <switch/services/applet.h>
#include <string>
#include <vector>
#include <array>
#include <sstream>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>
#include <optional>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <iomanip>
#include <cctype>
#include "stb_image.h"
// Fallback declarations in case the minimal stb header wasn't visible for some reason
extern "C" unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y,
                                                int* channels_in_file, int desired_channels);
extern "C" void stbi_image_free(void* retval_from_stbi_load);
#ifndef STBI_rgb_alpha
#define STBI_rgb_alpha 4
#endif

#include "romm/config.hpp"
#include "romm/account.hpp"
#include "romm/account_screen.hpp"
#include "romm/session.hpp"
#include "romm/status.hpp"
#include "romm/api.hpp"
#include "romm/filesystem.hpp"
#include "romm/input.hpp"
#include "romm/job_manager.hpp"
#include "romm/logger.hpp"
#include "romm/http_common.hpp"
#include "romm/update.hpp"
#include "romm/self_update.hpp"
#include "romm/version.hpp"
#include "romm/filesystem.hpp"
#include "romm/errors.hpp"
#include "romm/downloader.hpp"
#include "romm/cover_loader.hpp"
#include "romm/planner.hpp"
#include "romm/platform_prefs.hpp"
#include "romm/queue_policy.hpp"
#include "romm/queue_store.hpp"
#include "romm/speed_test.hpp"
#include "romm/text.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/render.hpp"
#include "romm/app/app.hpp"

using romm::Config;
using romm::decodeUtf8;
using romm::foldCodepointToAscii;
using romm::foldUtf8ToAscii;
using romm::humanSize;
using romm::normalizeSearchText;
using romm::Status;
using romm::ui::drawText;
using romm::ui::loadHd44780Font;

struct ScrollHold {
    int dir{0}; // -1 up, 1 down
    Uint32 nextMs{0};
    int repeats{0};
};

static bool promptAccountText(const char* title, const char* guide, std::string& value) {
    SwkbdConfig keyboard;
    if (R_FAILED(swkbdCreate(&keyboard, 0))) {
        return false;
    }
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, title);
    swkbdConfigSetGuideText(&keyboard, guide);
    swkbdConfigSetInitialText(&keyboard, value.c_str());
    char text[512] = {};
    Result result = swkbdShow(&keyboard, text, sizeof(text));
    swkbdClose(&keyboard);
    if (R_FAILED(result)) {
        return false;
    }
    value = text;
    return true;
}

// libnx's default TCP receive buffer tops out at 256 KiB. Throughput is bounded by
// window / round-trip time, and Switch Wi-Fi round trips under load are often
// 200-500 ms, which caps downloads below 1 MB/s. Allow the window to grow to 4 MiB
// (transfer memory cost: sb_efficiency * buffer maxima, about 17 MiB).
static Result initializeSockets() {
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.tcp_rx_buf_size = 0x40000;
    cfg.tcp_rx_buf_max_size = 0x400000;
    Result rc = socketInitialize(&cfg);
    if (R_FAILED(rc)) {
        rc = socketInitializeDefault();
    }
    return rc;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    initializeSockets();
    std::thread speedTestThread;
#if HAS_NXLINK
    int nxfd = nxlinkStdio();
    if (nxfd >= 0) {
        romm::logLine("nxlink stdout active.");
    } else {
        consoleDebugInit(debugDevice_SVC); // forward to svc debug for nxlink -s listeners
        romm::logLine("nxlink stdout NOT active; using debug SVC output.");
    }
#else
    consoleDebugInit(debugDevice_SVC);
#endif
    nifmInitialize(NifmServiceType_User);
    fsdevMountSdmc();
    timeInitialize();
    psmInitialize();

    // Initialize logging after SD is mounted so early messages persist.
    romm::initLogFile();
    romm::logLine("Startup.");

    std::string selfNroPath;

    // Determine our running NRO path. On Switch homebrew, argv[0] is typically sdmc:/.../app.nro.
    // Enforce a canonical install location under /switch/ so apply-on-restart is predictable.
    if (argc > 0 && argv && argv[0]) {
        selfNroPath = argv[0];
    }
    selfNroPath = romm::canonicalSelfNroPath(selfNroPath);
    romm::logLine("Self NRO path: " + selfNroPath);

    // If a staged update exists from a prior session, apply it before starting the UI.
    {
        (void)romm::applyPendingSelfUpdate(selfNroPath, romm::kUpdatePendingPath,
                                           [](const std::string& msg) { romm::logLine(msg); });
    }

    bool romfsReady = false;
    Result rromfs = romfsInit();
    if (R_SUCCEEDED(rromfs)) {
        romfsReady = true;
        romm::logLine("romfs mounted.");
        if (!loadHd44780Font()) {
            romm::logLine("HD44780 font load failed; using built-in glyphs.");
        }
    } else {
        romm::logLine("romfs mount failed; using built-in glyphs.");
    }

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_GameController* pad = nullptr;
    int numJoy = 0;
    romm::App app;
    Config& config = app.config;
    romm::SessionConfig& session = app.session;
    romm::AccountController& account = app.account;
    Status& status = app.status;
    romm::ui::RenderState& renderState = app.render;
    bool& running = app.running;
    bool& storageInitialized = app.storageInitialized;
    romm::RomBrowser& browser = app.browser;
    std::string accountError;
    bool configReady = false;

    romm::initializeUpdaterStatus(app);

    std::string cfgError;
    romm::ErrorInfo cfgErrInfo;
    ScrollHold scrollHold;
    auto resetNav = [&]() {
        status.navStack.clear();
    };

    auto persistQueueState = [&]() {
        romm::persistQueueState(status);
    };

    romm::startRomBrowserWorkers(browser);
    romm::startEnrichWorker(app.enrichment);
    romm::startDiagnosticsWorker(app.serverProbe);
    romm::startUpdaterWorkers(app.updater);

    // Use positional button codes on Switch (A=bottom, B=right, X=left, Y=top).
    // We keep the UI text in Nintendo labels, but map input based on what SDL actually reports.
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software"); // enforce software before creating renderer
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
        romm::logLine(std::string("SDL_Init failed: ") + SDL_GetError());
        goto exit_app;
    }

    SDL_GameControllerEventState(SDL_ENABLE);
    numJoy = SDL_NumJoysticks();
    romm::logLine("Joysticks detected: " + std::to_string(numJoy));
    if (numJoy > 0) {
        for (int i = 0; i < numJoy; ++i) {
            if (SDL_IsGameController(i)) {
                pad = SDL_GameControllerOpen(i);
                if (pad) {
                    romm::logLine("Opened controller index " + std::to_string(i));
                    break;
                }
            }
        }
        if (!pad) {
            romm::logLine("No compatible controller opened.");
        }
    }

    window = SDL_CreateWindow("RomM Switch Client", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                              SDL_WINDOW_FULLSCREEN);
    if (!window) {
        romm::logLine(std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        goto exit_app;
    }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        romm::logLine(std::string("SDL_CreateRenderer (software) failed: ") + SDL_GetError());
        goto exit_app;
    } else {
        romm::logLine("Using SDL software renderer.");
    }

    // Prevent system sleep and screen dimming while the app is active to avoid download interruptions.
    appletSetAutoSleepDisabled(true);
    appletSetMediaPlaybackState(true);
    romm::logLine("Auto-sleep disabled; media playback state set to keep screen on.");

    configReady = romm::loadConfig(config, cfgError, &cfgErrInfo);
    account.restore(config, accountError);
    session.replace(config);
    renderState.covers.start();
    if (!configReady && config.serverUrl.empty()) {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.currentView = Status::View::ACCOUNT;
        status.platformPrefs = romm::defaultPlatformPrefs();
    } else {
        romm::setLogLevelFromString(config.logLevel);
        romm::logLine("Config loaded.");
        romm::logLine(" server_url=" + config.serverUrl);
        romm::logLine(" download_dir=" + config.downloadDir);
        romm::logLine(std::string(" fat32_safe=") + (config.fat32Safe ? "true" : "false"));

        romm::loadStagedUpdateState(app);
        // Load platform prefs and stash in status for planner use.
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            status.platformPrefs = romm::defaultPlatformPrefs();
        }
        {
            std::string prefsErr;
            romm::PlatformPrefs prefs;
            if (romm::loadPlatformPrefs(config.platformPrefsMode, config.platformPrefsPathSd,
                                        config.platformPrefsPathRomfs, prefs, prefsErr)) {
                romm::logLine("Platform prefs loaded (mode=" + config.platformPrefsMode + ")");
                std::lock_guard<std::mutex> lock(status.mutex);
                status.platformPrefs = prefs;
            } else if (!prefsErr.empty()) {
                romm::logLine("Platform prefs load failed: " + prefsErr);
            }
        }
        romm::ensureDirectory(config.downloadDir);
        if (!config.speedTestUrl.empty()) {
            // Kick off a background speed test (20MB range) without blocking UI; join on exit.
            const Config cfgCopy = config;
            {
                std::lock_guard<std::mutex> lock(status.mutex);
                status.lastSpeedMBps = -1.0; // pending
            }
            speedTestThread = std::thread([cfgCopy, &status]() {
                std::string err;
                constexpr uint64_t kProbeBytes = 40ULL * 1024ULL * 1024ULL;
                if (romm::runSpeedTest(cfgCopy, status, kProbeBytes, err)) {
                    std::lock_guard<std::mutex> lock(status.mutex);
                    romm::logLine("Startup speed test: " + std::to_string(status.lastSpeedMBps) + " MB/s");
                } else {
                    std::lock_guard<std::mutex> lock(status.mutex);
                    status.lastSpeedMBps = -2.0; // failed
                    romm::logLine("Startup speed test failed: " + err);
                }
            });
        }
        std::string histErr;
        if (!romm::loadLocalManifests(status, config, histErr) && !histErr.empty()) {
            romm::logLine("Manifest load warning: " + histErr);
        }
        std::string queueErr;
        if (!romm::loadQueueState(status, config, queueErr) && !queueErr.empty()) {
            romm::logLine("Queue state load warning: " + queueErr);
        } else {
            persistQueueState();
        }
        storageInitialized = true;
        if (account.snapshot().signedIn || (configReady && !account.explicitlySignedOut())) {
            romm::requestPlatformList(app);
        } else {
            status.currentView = Status::View::ACCOUNT;
        }
    }

    // Main loop: poll input -> update state -> render current view
    while (running && appletMainLoop()) {
        app.nowMs = static_cast<uint64_t>(armTicksToNs(armGetSystemTick()) / 1000000ULL);
        const uint64_t accountNow = app.nowMs;
        account.tick(accountNow);
        if (auto credential = account.takeCredential()) {
            config.serverUrl = credential->serverUrl;
            config.apiToken = credential->accessToken;
            config.username.clear();
            config.password.clear();
            session.replace(config);
            romm::forgetLoadedRoms(app);
            browser.remoteSearch.games.clear();
            browser.remoteSearch.active = false;
            if (!storageInitialized) {
                romm::ensureDirectory(config.downloadDir);
                status.platformPrefs = romm::defaultPlatformPrefs();
                std::string error;
                romm::loadPlatformPrefs(config.platformPrefsMode, config.platformPrefsPathSd,
                                        config.platformPrefsPathRomfs, status.platformPrefs, error);
                romm::loadLocalManifests(status, config, error);
                romm::loadQueueState(status, config, error);
                storageInitialized = true;
            }
            status.currentView = Status::View::PLATFORMS;
            romm::requestPlatformList(app);
        }
        romm::pollPlatformList(app);
        // If a previous worker has finished, join and release it so we can start a fresh session.
        romm::reapDownloadWorkerIfDone();
        romm::pollRomFetch(app);
        romm::pollRemoteSearch(app);
        romm::pollServerProbe(app);
        romm::pollUpdater(app);
        romm::refreshVisibleRomsIfStale(app);
        renderState.covers.uploadFinishedCover(renderer);
        app.viewChangedThisFrame = false;
        bool& viewChangedThisFrame = app.viewChangedThisFrame;
        // TODO(nav): extract view transitions into a ViewController and align hints with mapping.
        // Adjust selection index based on current view (platforms/roms/queue)
        auto adjustSelection = [&](int dir) {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (status.currentView == Status::View::PLATFORMS) {
                status.selectedPlatformIndex =
                    std::max(0, std::min((int)status.platforms.size() - 1, status.selectedPlatformIndex + dir));
            } else if (status.currentView == Status::View::ROMS || status.currentView == Status::View::DETAIL) {
                status.selectedRomIndex =
                    std::max(0, std::min((int)status.roms.size() - 1, status.selectedRomIndex + dir));
            } else if (status.currentView == Status::View::QUEUE) {
                if (status.queueReorderActive) {
                    if (status.downloadQueue.empty()) {
                        return;
                    }
                    // Don't allow reordering across any active/non-pending prefix.
                    int barrier = 0;
                    while (barrier < (int)status.downloadQueue.size() &&
                           status.downloadQueue[(size_t)barrier].state != romm::QueueState::Pending) {
                        barrier++;
                    }
                    if (barrier >= (int)status.downloadQueue.size()) {
                        return;
                    }
                    if (status.selectedQueueIndex < barrier) {
                        status.selectedQueueIndex = barrier;
                    }
                    int idx = status.selectedQueueIndex;
                    int next = idx + dir;
                    if (next < barrier || next >= (int)status.downloadQueue.size()) {
                        return;
                    }
                    // Only pending items are reorderable; keep it strict for worker safety.
                    if (status.downloadQueue[(size_t)idx].state != romm::QueueState::Pending ||
                        status.downloadQueue[(size_t)next].state != romm::QueueState::Pending) {
                        return;
                    }
                    std::swap(status.downloadQueue[(size_t)idx], status.downloadQueue[(size_t)next]);
                    status.selectedQueueIndex = next;
                    status.downloadQueueRevision++;
                } else {
                    status.selectedQueueIndex =
                        std::max(0, std::min((int)status.downloadQueue.size() - 1, status.selectedQueueIndex + dir));
                }
            }
        };
        romm::pollEnrichedRom(app);
        romm::applyWorkerEvents(status);

        SDL_Event e;
        // Handle input events until a view change occurs (then render the new view before more input)
        while (!viewChangedThisFrame && SDL_PollEvent(&e)) {
            romm::Action act = romm::translateEvent(e);
            if (act != romm::Action::None) {
                romm::logDebug("Input action: " + std::to_string(static_cast<int>(act)), "INPUT");
            }
            if (status.currentView == Status::View::ACCOUNT && act != romm::Action::Quit) {
                auto ensureServer = [&]() {
                    if (!config.serverUrl.empty()) {
                        return true;
                    }
                    std::string url;
                    if (!promptAccountText("RomM server", "Enter your RomM URL (https://...)", url)) {
                        return false;
                    }
                    if (!romm::normalizeServerUrl(url, config.serverUrl)) {
                        account.showError("Enter a valid RomM server URL.");
                        return false;
                    }
                    return true;
                };
                const auto phase = account.snapshot().phase;
                const bool pairingBusy = phase == romm::AccountSnapshot::Phase::Starting ||
                                         phase == romm::AccountSnapshot::Phase::Waiting ||
                                         phase == romm::AccountSnapshot::Phase::Exchanging;
                if (act == romm::Action::Select && !pairingBusy && ensureServer()) {
                    account.begin(config.serverUrl, accountNow);
                } else if (act == romm::Action::OpenQueue && !pairingBusy && ensureServer()) {
                    std::string code;
                    if (promptAccountText(
                            "Token pairing code",
                            "Create a dedicated SwitchRomM token in RomM, then enter its 8-digit pairing code", code)) {
                        account.exchange(config.serverUrl, code, accountNow);
                    }
                } else if (act == romm::Action::StartDownload) {
                    std::string error;
                    if (account.forget(config, error)) {
                        session.replace(config);
                        ++browser.platformGeneration;
                        romm::forgetLoadedRoms(app);
                        status.platforms.clear();
                    } else {
                        account.showError(error);
                    }
                } else if (act == romm::Action::OpenUpdater) {
                    if (!status.downloadQueue.empty()) {
                        account.showError("Clear the pending download queue before changing servers.");
                    } else {
                        std::string url = config.serverUrl, normalized;
                        if (promptAccountText("RomM server", "Enter the server URL (https://...)", url)) {
                            if (!romm::normalizeServerUrl(url, normalized)) {
                                account.showError("Enter a valid RomM server URL.");
                            } else if (normalized != config.serverUrl) {
                                std::string error;
                                if (!account.selectServer(config, normalized, error)) {
                                    account.showError(error);
                                    continue;
                                }
                                session.replace(config);
                                romm::forgetLoadedRoms(app);
                                status.platforms.clear();
                            }
                        }
                    }
                } else if (act == romm::Action::Back) {
                    account.cancel();
                    if (!status.platforms.empty()) {
                        status.currentView = Status::View::PLATFORMS;
                    }
                }
                continue;
            }
            switch (act) {
                case romm::Action::Quit:
                    running = false;
                    romm::stopDownloadWorker();
                    break;
                case romm::Action::Up:
                    adjustSelection(-1);
                    scrollHold.dir = -1;
                    scrollHold.nextMs = SDL_GetTicks() + 240;
                    scrollHold.repeats = 0;
                    break;
                case romm::Action::Down:
                    adjustSelection(1);
                    scrollHold.dir = 1;
                    scrollHold.nextMs = SDL_GetTicks() + 240;
                    scrollHold.repeats = 0;
                    break;
                case romm::Action::Left:
                    romm::cycleRomFilter(app);
                    break;
                case romm::Action::Right:
                    romm::cycleRomSort(app);
                    break;
                case romm::Action::Select: {
                    // A/Select: context-sensitive (fetch ROMs, open detail, or enqueue)
                    Status::View currentView;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        currentView = status.currentView;
                    }
                    if (currentView == Status::View::UPDATER) {
                        romm::requestUpdateCheck(app);
                        viewChangedThisFrame = true;
                        break;
                    }
                    if (currentView == Status::View::QUEUE) {
                        bool didToggle = false;
                        bool nowActive = false;
                        {
                            std::lock_guard<std::mutex> lock(status.mutex);
                            if (!status.downloadQueue.empty()) {
                                if (!status.queueReorderActive) {
                                    // Only allow reordering within the pending tail (don't cross active download
                                    // prefix).
                                    int barrier = 0;
                                    while (barrier < (int)status.downloadQueue.size() &&
                                           status.downloadQueue[(size_t)barrier].state != romm::QueueState::Pending) {
                                        barrier++;
                                    }
                                    if (barrier >= (int)status.downloadQueue.size()) {
                                        romm::logLine("Queue reorder: no pending items to move.");
                                    } else {
                                        if (status.selectedQueueIndex < barrier) {
                                            status.selectedQueueIndex = barrier;
                                        }
                                        // Require pending state for selection.
                                        if (status.downloadQueue[(size_t)status.selectedQueueIndex].state ==
                                            romm::QueueState::Pending) {
                                            status.queueReorderActive = true;
                                            didToggle = true;
                                            nowActive = true;
                                        } else {
                                            romm::logLine("Queue reorder: selected item is not pending; cannot move.");
                                        }
                                    }
                                } else {
                                    status.queueReorderActive = false;
                                    didToggle = true;
                                    nowActive = false;
                                }
                            }
                        }
                        if (didToggle) {
                            if (!nowActive) {
                                persistQueueState();
                            }
                            romm::logLine(std::string("Queue reorder ") + (nowActive ? "enabled" : "disabled") +
                                          " idx=" + std::to_string(status.selectedQueueIndex));
                        }
                        break;
                    }
                    if (currentView == Status::View::PLATFORMS) {
                        romm::openSelectedPlatform(app);
                    } else if (currentView == Status::View::ROMS) {
                        {
                            std::lock_guard<std::mutex> lock(status.mutex);
                            if (!status.roms.empty()) {
                                status.currentView = Status::View::DETAIL;
                                viewChangedThisFrame = true;
                                romm::logLine("Open DETAIL for idx=" + std::to_string(status.selectedRomIndex));
                            }
                        }
                        renderState.traceNextFrames(8);
                    } else if (currentView == Status::View::DETAIL) {
                        romm::queueSelectedRom(app);
                    } else if (currentView == Status::View::DIAGNOSTICS) {
                        romm::exportDiagnosticsSummary(app);
                        if (!app.serverProbe.busy()) {
                            romm::requestServerProbe(app);
                        }
                    }
                    break;
                }
                case romm::Action::OpenSearch: {
                    if ((status.currentView == Status::View::PLATFORMS || status.currentView == Status::View::ERROR ||
                         status.currentView == Status::View::DIAGNOSTICS) &&
                        !status.downloadWorkerRunning.load()) {
                        romm::abandonLibraryRequests(app);
                        ++status.diagnosticsProbeGeneration;
                        status.diagnosticsProbeInFlight = false;
                        status.netBusy = false;
                        status.netBusyWhat.clear();
                        status.currentView = Status::View::ACCOUNT;
                        viewChangedThisFrame = true;
                        break;
                    }
                    // Minus: ROM search (ROMS view) OR queue delete (QUEUE view when reorder-active).
                    {
                        const bool didDelete = romm::removePickedUpQueueItem(app);
                        if (didDelete) {
                            break;
                        }
                    }

                    romm::editRomSearch(app);
                    break;
                }
                case romm::Action::OpenDiagnostics: {
                    {
                        bool toggled = false;
                        bool now = false;
                        std::lock_guard<std::mutex> lock(status.mutex);
                        if (status.currentView == Status::View::DOWNLOADING) {
                            status.burnInMode = !status.burnInMode;
                            toggled = true;
                            now = status.burnInMode;
                        }
                        if (toggled) {
                            romm::logLine(std::string("Burn-in prevention screen ") + (now ? "enabled" : "disabled") +
                                          ".");
                            viewChangedThisFrame = true;
                            break;
                        }
                    }
                    bool shouldProbe = false;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        if (status.currentView == Status::View::PLATFORMS) {
                            status.prevDiagnosticsView = status.currentView;
                            status.currentView = Status::View::DIAGNOSTICS;
                            viewChangedThisFrame = true;
                            shouldProbe = !status.diagnosticsProbeInFlight;
                        } else if (status.currentView == Status::View::DIAGNOSTICS) {
                            shouldProbe = !status.diagnosticsProbeInFlight;
                        } // Ignore from all other views.
                    }
                    if (shouldProbe) {
                        romm::requestServerProbe(app);
                    }
                    break;
                }
                case romm::Action::OpenUpdater: {
                    bool opened = false;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        if (status.currentView == Status::View::PLATFORMS) {
                            status.prevUpdaterView = status.currentView;
                            status.currentView = Status::View::UPDATER;
                            opened = true;
                        }
                    }
                    if (opened) {
                        romm::logLine("Opened UPDATER view.");
                        renderState.traceNextFrames(6);
                        viewChangedThisFrame = true;
                    }
                    break;
                }
                case romm::Action::Back: {
                    // B/Back: navigate up one level or return from queue
                    Status::View cur;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        cur = status.currentView;
                    }
                    romm::logLine(std::string("Back pressed in view=") + romm::ui::viewName(cur));
                    bool persistQueueAfter = false;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        // Allow cancelling a platform ROM fetch while staying on PLATFORMS.
                        if (cur == Status::View::PLATFORMS && status.netBusy.load()) {
                            romm::cancelRomFetchLocked(app);
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::ROMS) {
                            status.currentView = Status::View::PLATFORMS;
                            browser.remoteSearch.clear();
                            resetNav();
                            renderState.traceNextFrames(8);
                            romm::logLine("Back to PLATFORMS.");
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::DETAIL) {
                            status.currentView = Status::View::ROMS;
                            renderState.traceNextFrames(8);
                            romm::logLine("Back to ROMS from DETAIL.");
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::DOWNLOADING) {
                            status.currentView = Status::View::QUEUE;
                            status.burnInMode = false;
                            renderState.traceNextFrames(8);
                            romm::logLine("Back to QUEUE from DOWNLOADING.");
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::QUEUE) {
                            if (status.queueReorderActive) {
                                status.queueReorderActive = false;
                                // Persist order changes as the user "drops" the selection.
                                // (No per-swap disk writes; this keeps SD I/O low.)
                                romm::logLine("Queue reorder disabled.");
                                persistQueueAfter = true;
                                viewChangedThisFrame = true;
                            } else {
                                Status::View dest = status.prevQueueView;
                                if (dest == Status::View::QUEUE || dest == Status::View::DOWNLOADING) {
                                    dest = Status::View::PLATFORMS;
                                }
                                status.currentView = dest;
                                renderState.traceNextFrames(8);
                                romm::logLine(std::string("Back from QUEUE to ") + romm::ui::viewName(dest) + ".");
                                viewChangedThisFrame = true;
                            }
                        } else if (cur == Status::View::PLATFORMS) {
                            romm::logLine("Back on PLATFORMS ignored.");
                        } else if (cur == Status::View::DIAGNOSTICS) {
                            status.currentView = status.prevDiagnosticsView;
                            renderState.traceNextFrames(8);
                            romm::logLine(std::string("Back from DIAGNOSTICS to ") +
                                          romm::ui::viewName(status.currentView) + ".");
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::UPDATER) {
                            status.currentView = status.prevUpdaterView;
                            renderState.traceNextFrames(8);
                            romm::logLine(std::string("Back from UPDATER to ") +
                                          romm::ui::viewName(status.currentView) + ".");
                            viewChangedThisFrame = true;
                        } else if (cur == Status::View::ERROR) {
                            running = false;
                        }
                    }
                    if (persistQueueAfter) {
                        persistQueueState();
                    }
                    break;
                }
                case romm::Action::OpenQueue:
                    // Y/X: open queue from any view; remember where we came from (except downloading)
                    // Only update prevQueueView if we're not already in QUEUE
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        if (status.currentView != Status::View::QUEUE &&
                            status.currentView != Status::View::DOWNLOADING) { // keep last real view (plat/roms/detail)
                            status.prevQueueView = status.currentView;
                        }
                        status.currentView = Status::View::QUEUE;
                        status.selectedQueueIndex = 0;
                        status.queueReorderActive = false;
                        romm::logLine(std::string("Opened queue view from ") +
                                      romm::ui::viewName(status.prevQueueView) +
                                      " items=" + std::to_string(status.downloadQueue.size()));
                    }
                    renderState.traceNextFrames(8);
                    viewChangedThisFrame = true;
                    break;
                case romm::Action::StartDownload: {
                    Status::View v;
                    {
                        std::lock_guard<std::mutex> lock(status.mutex);
                        v = status.currentView;
                    }
                    if (v == Status::View::UPDATER) {
                        romm::requestUpdateDownload(app);
                        viewChangedThisFrame = true;
                        break;
                    }
                }
                    // X in QUEUE: start downloads and show downloading view
                    // TODO(queue UX): dedupe entries and surface per-item failures/history in UI.
                    {
                        bool allowStart = false;
                        {
                            std::lock_guard<std::mutex> lock(status.mutex);
                            allowStart = (status.currentView == Status::View::QUEUE && !status.downloadQueue.empty());
                        }
                        if (allowStart) {
                            if (status.downloadWorkerRunning.load()) {
                                romm::logLine("Download already running; opening DOWNLOADING view.");
                                std::lock_guard<std::mutex> lock(status.mutex);
                                status.currentView = Status::View::DOWNLOADING;
                                renderState.traceNextFrames(8);
                                viewChangedThisFrame = true;
                            } else {
                                {
                                    std::lock_guard<std::mutex> lock(status.mutex);
                                    status.currentView = Status::View::DOWNLOADING;
                                    status.burnInMode = false;
                                    status.currentDownloadIndex.store(0);
                                    status.currentDownloadedBytes.store(0);
                                    status.totalDownloadedBytes.store(0);
                                    status.totalDownloadBytes.store(0);
                                    status.downloadCompleted = false; // clear any prior completion banner
                                    for (auto& q : status.downloadQueue) {
                                        uint64_t sz = q.bundle.totalSize();
                                        if (sz == 0) {
                                            sz = q.game.sizeBytes;
                                        }
                                        status.totalDownloadBytes.fetch_add(sz);
                                    }
                                    if (!status.downloadQueue.empty()) {
                                        const auto& first = status.downloadQueue[0];
                                        uint64_t firstSize = first.bundle.totalSize();
                                        if (firstSize == 0) {
                                            firstSize = first.game.sizeBytes;
                                        }
                                        status.currentDownloadSize.store(firstSize);
                                        status.currentDownloadTitle =
                                            first.bundle.title.empty() ? first.game.title : first.bundle.title;
                                        status.downloadQueue[0].state = romm::QueueState::Downloading;
                                        status.downloadQueueRevision++;
                                    }
                                }
                                romm::logLine(
                                    "Starting downloads for queue size=" + std::to_string(status.downloadQueue.size()) +
                                    " totalBytes=" + std::to_string(status.totalDownloadBytes.load()));
                                startDownloadWorker(status, config);
                                renderState.traceNextFrames(8);
                                viewChangedThisFrame = true;
                            }
                        } else {
                            romm::logLine("StartDownload ignored: not in the queue view or the queue is empty.");
                        }
                    }
                    break;
                default:
                    break;
            }
        }

        // Hold-to-scroll with acceleration using controller D-pad
        if (pad) {
            bool upHeld = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP);
            bool downHeld = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
            int dir = 0;
            if (upHeld && !downHeld) {
                dir = -1;
            } else if (downHeld && !upHeld) {
                dir = 1;
            }
            Uint32 now = SDL_GetTicks();
            if (dir == 0) {
                scrollHold.dir = 0;
                scrollHold.repeats = 0;
            } else {
                if (scrollHold.dir != dir) {
                    scrollHold.dir = dir;
                    scrollHold.repeats = 0;
                    scrollHold.nextMs = now + 300;
                } else if (now >= scrollHold.nextMs) {
                    int step = dir;
                    adjustSelection(step);
                    scrollHold.repeats++;
                    Uint32 interval = 140;
                    if (scrollHold.repeats > 5) {
                        interval = 90;
                    }
                    if (scrollHold.repeats > 12) {
                        interval = 60;
                    }
                    scrollHold.nextMs = now + interval;
                }
            }
        }

        romm::ui::renderFrame(renderer, status, config, account.snapshot(), renderState);

        // Lightweight frame log for early frames to catch exit path
        if (renderState.frameCounter < 5) {
            std::string err = SDL_GetError();
            if (!err.empty()) {
                romm::logDebug("SDL error: " + err, "SDL");
                SDL_ClearError();
            }
            romm::logDebug("Frame " + std::to_string(renderState.frameCounter) +
                               " view=" + std::to_string(static_cast<int>(status.currentView)) +
                               " selP=" + std::to_string(status.selectedPlatformIndex) +
                               " selR=" + std::to_string(status.selectedRomIndex) + " plats=" +
                               std::to_string(status.platforms.size()) + " roms=" + std::to_string(status.roms.size()),
                           "UI");
        }
        renderState.frameCounter++;
    }

exit_app:
    romm::logLine("Exiting main loop. running=" + std::to_string(running));
    romm::stopDownloadWorker();
    persistQueueState();
    if (speedTestThread.joinable()) {
        speedTestThread.join();
    }
    account.shutdown();
    romm::stopRomBrowserWorkers(browser);
    app.enrichment.jobs.stop();
    app.serverProbe.stop();
    // Stop updater workers explicitly before tearing down sockets/NIFM.
    romm::stopUpdaterWorkers(app.updater);
    // Restore default sleep/dim behavior on exit.
    appletSetMediaPlaybackState(false);
    appletSetAutoSleepDisabled(false);
    renderState.covers.releaseTexture();
    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    if (window) {
        SDL_DestroyWindow(window);
    }
    if (pad) {
        SDL_GameControllerClose(pad);
    }
    SDL_Quit();
    if (romfsReady) {
        romfsExit();
    }
    renderState.covers.stop();
    psmExit();
    timeExit();
    // Avoid unmounting SD here: the logger holds an ofstream, and unmounting while handles
    // are still live can destabilize hbmenu on return. libnx will clean up mounts on exit.
    romm::shutdownLogFile();
    // Ensure libcurl/TLS cleanup runs before we tear down network services.
    romm::httpShutdown();
    nifmExit();
    socketExit();
    return 0;
}
