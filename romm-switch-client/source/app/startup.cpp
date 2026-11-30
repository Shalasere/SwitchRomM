#include "romm/app/startup.hpp"

#include "romm/app/updater_flow.hpp"
#include "romm/http_common.hpp"
#include "romm/logger.hpp"
#include "romm/paths.hpp"
#include "romm/self_update.hpp"
#include "romm/version.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/render.hpp"

#include <switch.h>
// libnx declares nxlinkStdio() in switch/runtime/nxlink.h (normally pulled in by switch.h).
#if __has_include(<switch/runtime/nxlink.h>)
#include <switch/runtime/nxlink.h>
#define HAS_NXLINK 1
#else
#define HAS_NXLINK 0
#endif

#include <cstdio>
#include <string>

namespace romm {

namespace {

// libnx's default TCP receive buffer tops out at 256 KiB. Throughput is bounded by
// window / round-trip time, and Switch Wi-Fi round trips under load are often
// 200-500 ms, which caps downloads below 1 MB/s. Allow the window to grow to 4 MiB
// (transfer memory cost: sb_efficiency * buffer maxima, about 17 MiB).
constexpr u32 kTcpReceiveBufferBytes = 0x40000;     // 256 KiB
constexpr u32 kTcpReceiveBufferMaxBytes = 0x400000; // 4 MiB

Result initializeSockets() {
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.tcp_rx_buf_size = kTcpReceiveBufferBytes;
    cfg.tcp_rx_buf_max_size = kTcpReceiveBufferMaxBytes;
    Result rc = socketInitialize(&cfg);
    if (R_FAILED(rc)) {
        rc = socketInitializeDefault();
    }
    return rc;
}

void redirectDebugOutput() {
#if HAS_NXLINK
    if (nxlinkStdio() >= 0) {
        logLine("nxlink stdout active.");
        return;
    }
    consoleDebugInit(debugDevice_SVC); // forward to svc debug for nxlink -s listeners
    logLine("nxlink stdout NOT active; using debug SVC output.");
#else
    consoleDebugInit(debugDevice_SVC);
#endif
}

void openFirstGameController(SdlVideo& video) {
    const int joysticks = SDL_NumJoysticks();
    logLine("Joysticks detected: " + std::to_string(joysticks));
    if (joysticks <= 0) {
        return;
    }
    for (int i = 0; i < joysticks; ++i) {
        if (SDL_IsGameController(i)) {
            video.pad = SDL_GameControllerOpen(i);
            if (video.pad) {
                logLine("Opened controller index " + std::to_string(i));
                return;
            }
        }
    }
    logLine("No compatible controller opened.");
}

} // namespace

void startSystemServices() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    initializeSockets();
    redirectDebugOutput();
    std::string curlError;
    if (!httpInit(curlError)) {
        std::fprintf(stderr, "HTTP init failed: %s\n", curlError.c_str());
    }
    nifmInitialize(NifmServiceType_User);
    fsdevMountSdmc();
    timeInitialize();
    psmInitialize();
    // Before anything opens them: settings from releases up to 0.3.0 move from /switch/ to /config/.
    const int migrated = migrateAppData();
    // The log lives on the SD card, so it starts once the card is mounted.
    initLogFile();
    logLine("Startup.");
    if (migrated > 0) {
        logLine("Moved " + std::to_string(migrated) + " settings file(s) to " + kAppDataDir);
    }
}

void stopSystemServices() {
    psmExit();
    timeExit();
    shutdownLogFile();
    // libcurl's TLS cleanup needs the network services, so it runs before they stop.
    httpShutdown();
    nifmExit();
    socketExit();
}

void installStagedUpdate(int argc, char** argv) {
    // argv[0] is normally sdmc:/.../app.nro. Using one canonical install path under /switch/
    // keeps "apply on next launch" predictable.
    const std::string selfNroPath = canonicalSelfNroPath((argc > 0 && argv && argv[0]) ? argv[0] : "");
    logLine("Self NRO path: " + selfNroPath);
    applyPendingSelfUpdate(selfNroPath, kUpdatePendingPath, appVersion(), sha256OfFile,
                           [](const std::string& msg) { logLine(msg); });
}

bool mountRomfs() {
    if (R_FAILED(romfsInit())) {
        logWarn("romfs mount failed; using the built-in platform preferences.");
        return false;
    }
    logLine("romfs mounted.");
    return true;
}

bool openSdlVideo(SdlVideo& video) {
    // Report buttons by position (A=bottom, B=right, X=left, Y=top). On-screen hints use the
    // Nintendo labels, but input is mapped from what SDL actually reports.
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software"); // must be set before the renderer is created
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
        logError(std::string("SDL_Init failed: ") + SDL_GetError());
        return false;
    }
    SDL_GameControllerEventState(SDL_ENABLE);
    openFirstGameController(video);

    video.window = SDL_CreateWindow("RomM Switch Client", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                    ui::kScreenWidth, ui::kScreenHeight, SDL_WINDOW_FULLSCREEN);
    if (!video.window) {
        logError(std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        return false;
    }
    video.renderer = SDL_CreateRenderer(video.window, -1, SDL_RENDERER_SOFTWARE);
    if (!video.renderer) {
        logError(std::string("SDL_CreateRenderer (software) failed: ") + SDL_GetError());
        return false;
    }
    logLine("Using SDL software renderer.");
    // Glyphs are textures on this renderer, so the fonts open after it.
    ui::openFonts(video.renderer);
    return true;
}

void closeSdlVideo(SdlVideo& video) {
    ui::closeFonts();
    if (video.renderer) {
        SDL_DestroyRenderer(video.renderer);
    }
    if (video.window) {
        SDL_DestroyWindow(video.window);
    }
    if (video.pad) {
        SDL_GameControllerClose(video.pad);
    }
    SDL_Quit();
    video = SdlVideo{};
}

void setKeepAwake(bool keepAwake) {
    appletSetAutoSleepDisabled(keepAwake);
    appletSetMediaPlaybackState(keepAwake);
    logLine(keepAwake ? "Downloading: auto-sleep and screen dimming paused."
                      : "Auto-sleep and screen dimming restored.");
}

bool launchedAsApplet() {
    const AppletType type = appletGetAppletType();
    const bool applet = type != AppletType_Application && type != AppletType_SystemApplication;
    if (applet) {
        logLine("Running in applet mode (album launch): memory is limited.");
    }
    return applet;
}

} // namespace romm
