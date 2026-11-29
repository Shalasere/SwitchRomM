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
    constexpr const char* kUpdatePendingPath = "sdmc:/switch/romm_switch_client/update_pending.txt";

    // Determine our running NRO path. On Switch homebrew, argv[0] is typically sdmc:/.../app.nro.
    // Enforce a canonical install location under /switch/ so apply-on-restart is predictable.
    if (argc > 0 && argv && argv[0]) {
        selfNroPath = argv[0];
    }
    selfNroPath = romm::canonicalSelfNroPath(selfNroPath);
    romm::logLine("Self NRO path: " + selfNroPath);

    // If a staged update exists from a prior session, apply it before starting the UI.
    {
        (void)romm::applyPendingSelfUpdate(selfNroPath, kUpdatePendingPath,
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

    // Fetching a ROM's file list before queueing runs off the UI thread (it can take seconds).
    struct EnrichRequest {
        Config config;
        romm::Game game;
        uint64_t generation{0};
    };

    struct EnrichResult {
        uint64_t generation{0};
        bool ok{false};
        romm::Game game;
        std::string error;
        romm::ErrorInfo info;
    };

    romm::LatestJobWorker<EnrichRequest, EnrichResult> enrichJobs;
    uint64_t enrichGeneration = 0;
    bool enrichInFlight = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.updateStatus = "Press A to check for updates.";
    }

    struct DiagProbeReq {
        Config config;
        uint64_t generation{0};
    };

    struct DiagProbeResult {
        uint64_t generation{0};
        bool ok{false};
        std::string detail;
        romm::ErrorInfo errorInfo{};
    };

    struct UpdateCheckReq {
        Config config;
        uint64_t generation{0};
    };

    struct UpdateCheckResult {
        uint64_t generation{0};
        bool ok{false};
        romm::GitHubRelease release;
        romm::GitHubAsset asset;
        bool updateAvailable{false};
        std::string error;
        romm::ErrorInfo errorInfo{};
    };

    struct UpdateDownloadReq {
        Config config;
        uint64_t generation{0};
        std::string url;
        std::string outPath;
        uint64_t expectedSizeBytes{0};
        std::string expectedSha256; // lowercase hex; empty when the release publishes no digest
    };

    struct UpdateDownloadResult {
        uint64_t generation{0};
        bool ok{false};
        std::string outPath;
        uint64_t bytes{0};
        std::string error;
        romm::ErrorInfo errorInfo{};
    };

    romm::LatestJobWorker<DiagProbeReq, DiagProbeResult> diagProbeJobs;
    romm::LatestJobWorker<UpdateCheckReq, UpdateCheckResult> updateCheckJobs;
    romm::LatestJobWorker<UpdateDownloadReq, UpdateDownloadResult> updateDownloadJobs;
    uint64_t updateGeneration = 0;
    uint64_t updateCheckGenSubmitted = 0;
    uint64_t updateDownloadGenSubmitted = 0;
    std::string cfgError;
    romm::ErrorInfo cfgErrInfo;
    ScrollHold scrollHold;
    auto resetNav = [&]() {
        status.navStack.clear();
    };

    auto runDiagProbe = [&](const Config& config) -> DiagProbeResult {
        DiagProbeResult out;
        std::string body;
        std::string err;
        romm::ErrorInfo info;
        const std::string url = config.serverUrl + "/api/platforms?limit=1";
        if (!romm::fetchBinary(config, url, body, err, &info)) {
            out.ok = false;
            out.detail = err;
            out.errorInfo = info;
            return out;
        }
        out.ok = true;
        out.detail = "HTTP OK";
        return out;
    };

    auto exportDiagnosticsSummary = [&]() {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            lines.push_back("Diagnostics Summary");
            lines.push_back("View=" + std::string(romm::ui::viewName(status.currentView)));
            lines.push_back("ServerURL=" + config.serverUrl);
            lines.push_back("DownloadDir=" + config.downloadDir);
            lines.push_back("TimeoutSec=" + std::to_string(config.httpTimeoutSeconds));
            lines.push_back(std::string("Fat32Safe=") + (config.fat32Safe ? "true" : "false"));
            lines.push_back("LogLevel=" + config.logLevel);
            lines.push_back("CurrentPlatformSlug=" + status.currentPlatformSlug);
            lines.push_back("ROMsVisible=" + std::to_string(status.roms.size()) +
                            " ROMsAll=" + std::to_string(status.romsAll.size()));
            lines.push_back("ROMFilter=" + std::string(romFilterLabel(status.romFilter)) +
                            " Sort=" + std::string(romSortLabel(status.romSort)) + " Search=" + status.romSearchQuery);
            lines.push_back("Queue=" + std::to_string(status.downloadQueue.size()) +
                            " History=" + std::to_string(status.downloadHistory.size()) +
                            " WorkerRunning=" + std::string(status.downloadWorkerRunning.load() ? "yes" : "no"));
            lines.push_back(
                "ServerReachableKnown=" + std::string(status.diagnosticsServerReachableKnown ? "yes" : "no") +
                " Reachable=" + std::string(status.diagnosticsServerReachable ? "yes" : "no") +
                " ProbeInFlight=" + std::string(status.diagnosticsProbeInFlight ? "yes" : "no"));
            if (!status.diagnosticsLastProbeDetail.empty()) {
                lines.push_back("ProbeDetail=" + status.diagnosticsLastProbeDetail);
            }
            lines.push_back("LastErrorType=" + std::string(romm::errorCategoryLabel(status.lastErrorInfo.category)) +
                            "/" + romm::errorCodeLabel(status.lastErrorInfo.code));
            if (!status.lastError.empty()) {
                lines.push_back("LastErrorDetail=" + status.lastError);
            }
            lines.push_back("SD_Free=" + humanSize(romm::getFreeSpace(config.downloadDir)));
        }
        romm::logLine("=== BEGIN DIAGNOSTICS SUMMARY ===");
        for (const auto& l : lines) {
            romm::logLine(l);
        }
        romm::logLine("=== END DIAGNOSTICS SUMMARY ===");
    };

    auto persistQueueState = [&]() {
        std::string qerr;
        if (!romm::saveQueueState(status, qerr)) {
            romm::logLine("Queue state save warning: " + qerr);
        }
    };

    auto submitDiagnosticsProbe = [&]() {
        DiagProbeReq req{};
        req.config = session.snapshot();
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            status.diagnosticsProbeGeneration++;
            req.generation = status.diagnosticsProbeGeneration;
            status.diagnosticsProbeInFlight = true;
            status.diagnosticsLastProbeMs = SDL_GetTicks();
            status.diagnosticsLastProbeDetail.clear();
        }
        diagProbeJobs.submit(req);
    };

    constexpr const char* kUpdateRepoOwner = "Shalasere";
    constexpr const char* kUpdateRepoName = "SwitchRomM";
    const std::string kUpdateLatestUrl =
        std::string("https://api.github.com/repos/") + kUpdateRepoOwner + "/" + kUpdateRepoName + "/releases/latest";

    auto submitUpdateCheck = [&]() {
        UpdateCheckReq req{};
        req.config = session.snapshot();
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            updateGeneration++;
            req.generation = updateGeneration;
            updateCheckGenSubmitted = req.generation;
            status.updateCheckInFlight = true;
            status.updateChecked = false;
            status.updateAvailable = false;
            status.updateError.clear();
            status.updateStatus = "Checking GitHub releases...";
        }
        updateCheckJobs.submit(req);
    };

    auto submitUpdateDownload = [&]() {
        UpdateDownloadReq req{};
        req.config = session.snapshot();
        const std::string updateDir = romm::computeUpdateDirFromDownloadDir(config.downloadDir);
        romm::ensureDirectory(updateDir);
        const std::string defaultStagedPath = romm::defaultStagedUpdatePath(updateDir);
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (!status.updateAvailable || status.updateAssetUrl.empty()) {
                status.updateStatus = "No update available to download.";
                return;
            }
            if (status.updateDownloadInFlight) {
                status.updateStatus = "Update download already in progress.";
                return;
            }
            updateGeneration++;
            req.generation = updateGeneration;
            updateDownloadGenSubmitted = req.generation;
            req.url = status.updateAssetUrl;
            // Always stage to the configured cache location (not the startup-only pending path).
            req.outPath = defaultStagedPath;
            req.expectedSizeBytes = status.updateAssetSizeBytes;
            req.expectedSha256 = status.updateAssetSha256;
            status.updateStagedPath = req.outPath;
            status.updateDownloadInFlight = true;
            status.updateDownloaded = false;
            status.updateError.clear();
            status.updateStatus = "Downloading update...";
        }
        updateDownloadJobs.submit(req);
    };

    romm::startRomBrowserWorkers(browser);
    enrichJobs.start([](const EnrichRequest& req) {
        EnrichResult result;
        result.generation = req.generation;
        result.game = req.game;
        result.ok = romm::enrichGameWithFiles(req.config, result.game, result.error, &result.info);
        return result;
    });
    diagProbeJobs.start([&](const DiagProbeReq& req) -> DiagProbeResult {
        DiagProbeResult out = runDiagProbe(req.config);
        out.generation = req.generation;
        return out;
    });
    updateCheckJobs.start([&](const UpdateCheckReq& req) -> UpdateCheckResult {
        const Config& config = req.config;
        UpdateCheckResult out;
        out.generation = req.generation;
        std::string err;
        romm::HttpTransaction tx;
        romm::HttpRequestOptions opt;
        opt.timeoutSec = (config.httpTimeoutSeconds > 0) ? config.httpTimeoutSeconds : 20;
        opt.keepAlive = true;
        opt.decodeChunked = true;
        opt.maxBodyBytes = 2 * 1024 * 1024;

        std::vector<std::pair<std::string, std::string>> headers;
        headers.emplace_back("User-Agent", "romm-switch-client");
        headers.emplace_back("Accept", "application/vnd.github+json");

        if (!romm::httpRequestBuffered("GET", kUpdateLatestUrl, headers, opt, tx, err)) {
            out.ok = false;
            out.error = err;
            out.errorInfo = romm::classifyError(err, romm::ErrorCategory::Network);
            return out;
        }
        if (tx.parsed.statusCode != 200) {
            out.ok = false;
            out.error = "GitHub latest release request failed (HTTP " + std::to_string(tx.parsed.statusCode) + ")";
            out.errorInfo.category = romm::ErrorCategory::Network;
            out.errorInfo.code = romm::ErrorCode::HttpStatus;
            out.errorInfo.httpStatus = tx.parsed.statusCode;
            out.errorInfo.retryable = false;
            out.errorInfo.userMessage = "GitHub API request failed.";
            out.errorInfo.detail = out.error;
            return out;
        }

        romm::GitHubRelease rel;
        if (!romm::parseGitHubLatestReleaseJson(tx.body, rel, err)) {
            out.ok = false;
            out.error = err;
            out.errorInfo = romm::classifyError(err, romm::ErrorCategory::Data);
            return out;
        }
        romm::GitHubAsset asset;
        if (!romm::pickReleaseNroAsset(rel, asset, err, "romm-switch-client.nro")) {
            out.ok = false;
            out.release = rel;
            out.error = err;
            out.errorInfo = romm::classifyError(err, romm::ErrorCategory::Data);
            return out;
        }

        out.ok = true;
        out.release = std::move(rel);
        out.asset = std::move(asset);
        out.updateAvailable = (romm::compareVersions(out.release.tagName, romm::appVersion()) > 0);
        return out;
    });
    updateDownloadJobs.start([&](const UpdateDownloadReq& req) -> UpdateDownloadResult {
        const Config& config = req.config;
        UpdateDownloadResult out;
        out.generation = req.generation;
        out.outPath = req.outPath;
        std::string err;

        const std::string tmp = req.outPath + ".part";
        std::FILE* f = std::fopen(tmp.c_str(), "wb");
        if (!f) {
            out.ok = false;
            out.error = "Failed to open update temp file for write: " + tmp;
            out.errorInfo = romm::classifyError(out.error, romm::ErrorCategory::Filesystem);
            return out;
        }

        romm::HttpRequestOptions opt;
        opt.timeoutSec = (config.httpTimeoutSeconds > 0) ? config.httpTimeoutSeconds : 20;
        opt.keepAlive = false;
        opt.decodeChunked = true;
        opt.followRedirects = true; // GitHub asset downloads commonly redirect to a CDN host

        std::vector<std::pair<std::string, std::string>> headers;
        headers.emplace_back("User-Agent", "romm-switch-client");
        headers.emplace_back("Accept", "application/octet-stream");
        romm::ParsedHttpResponse parsed;

        uint64_t bytes = 0;
        Sha256Context sha;
        sha256ContextCreate(&sha);
        bool ok = romm::httpRequestStreamed(
            "GET", req.url, headers, opt, parsed,
            [&](const char* data, size_t n) -> bool {
                if (!data || n == 0) {
                    return true;
                }
                size_t w = std::fwrite(data, 1, n, f);
                if (w != n) {
                    return false;
                }
                sha256ContextUpdate(&sha, data, n);
                bytes += (uint64_t)n;
                return true;
            },
            err);
        std::string actualSha256;
        {
            unsigned char digest[SHA256_HASH_SIZE];
            sha256ContextGetHash(&sha, digest);
            static const char* kHexDigits = "0123456789abcdef";
            for (unsigned char b : digest) {
                actualSha256.push_back(kHexDigits[b >> 4]);
                actualSha256.push_back(kHexDigits[b & 0xF]);
            }
        }
        std::fclose(f);
        out.bytes = bytes;
        if (!ok) {
            out.ok = false;
            out.error = err.empty() ? "Update download failed." : err;
            out.errorInfo = romm::classifyError(out.error, romm::ErrorCategory::Network);
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return out;
        }
        if (parsed.statusCode != 200) {
            out.ok = false;
            out.error = "Update download failed (HTTP " + std::to_string(parsed.statusCode) + ")";
            out.errorInfo.category = romm::ErrorCategory::Network;
            out.errorInfo.code = romm::ErrorCode::HttpStatus;
            out.errorInfo.httpStatus = parsed.statusCode;
            out.errorInfo.retryable = false;
            out.errorInfo.userMessage = "Download request failed.";
            out.errorInfo.detail = out.error;
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return out;
        }

        // Optional sanity check: ensure byte size matches the GitHub asset metadata.
        // If this fails, keep the payload for inspection; it may be an error page.
        bool sizeMismatch = (req.expectedSizeBytes > 0 && bytes != req.expectedSizeBytes);
        // GitHub publishes a SHA-256 per release asset; when present it must match exactly.
        const bool hashMismatch = !req.expectedSha256.empty() && actualSha256 != req.expectedSha256;
        if (req.expectedSha256.empty()) {
            romm::logLine("Update asset has no published SHA-256; checked size and NRO header only.");
        } else if (!hashMismatch) {
            romm::logLine("Update SHA-256 verified: " + actualSha256);
        }

        // Basic sanity check: NRO magic.
        if (!romm::fileLooksLikeNro(tmp) || sizeMismatch || hashMismatch) {
            // Read a small prefix so we can diagnose HTML/JSON error pages on-device.
            std::string prefixHex;
            std::string prefixAscii;
            {
                std::FILE* rf = std::fopen(tmp.c_str(), "rb");
                if (rf) {
                    unsigned char buf[64]{};
                    size_t rn = std::fread(buf, 1, sizeof(buf), rf);
                    std::fclose(rf);
                    prefixHex.reserve(rn * 3);
                    prefixAscii.reserve(rn);
                    static const char* kHex = "0123456789ABCDEF";
                    for (size_t i = 0; i < rn; ++i) {
                        unsigned char b = buf[i];
                        prefixHex.push_back(kHex[(b >> 4) & 0xF]);
                        prefixHex.push_back(kHex[b & 0xF]);
                        if (i + 1 < rn) {
                            prefixHex.push_back(' ');
                        }
                        unsigned char c = buf[i];
                        prefixAscii.push_back((c >= 32 && c < 127) ? static_cast<char>(c) : '.');
                    }
                }
            }

            // Keep the bad payload for inspection instead of deleting it.
            const std::string bad = req.outPath + ".bad";
            std::error_code ec;
            std::filesystem::remove(bad, ec);
            ec.clear();
            std::filesystem::rename(tmp, bad, ec);
            if (ec) {
                // If rename failed, fall back to deleting the temp to avoid leaving junk behind.
                std::error_code ec2;
                std::filesystem::remove(tmp, ec2);
            }

            out.ok = false;
            if (sizeMismatch) {
                out.error = "Downloaded update size mismatch (got " + std::to_string(bytes) + ", expected " +
                            std::to_string(req.expectedSizeBytes) + ").";
            } else if (hashMismatch) {
                out.error = "Downloaded update failed its SHA-256 check (got " + actualSha256 + ", expected " +
                            req.expectedSha256 + "). It was not installed.";
            } else {
                out.error = "Downloaded file does not look like a valid NRO.";
            }
            if (!prefixHex.empty()) {
                out.error += " Prefix(hex): " + prefixHex;
                out.error += " Prefix(ascii): " + prefixAscii;
            }
            out.error += " Saved as: " + bad;

            // Dump headers to log for support.
            if (!parsed.headersRaw.empty()) {
                romm::logLine("Update download headers:\n" + parsed.headersRaw);
            }
            out.errorInfo = romm::classifyError(out.error, romm::ErrorCategory::Data);
            return out;
        }

        std::error_code ec;
        std::filesystem::remove(req.outPath, ec); // overwrite any prior staged file
        ec.clear();
        std::filesystem::rename(tmp, req.outPath, ec);
        if (ec) {
            out.ok = false;
            out.error = "Failed to finalize staged update: " + ec.message();
            out.errorInfo = romm::classifyError(out.error, romm::ErrorCategory::Filesystem);
            std::error_code ec2;
            std::filesystem::remove(tmp, ec2);
            return out;
        }

        // Write the pending pointer so the update can be applied on next launch.
        if (!romm::writeTextFileEnsureParent(kUpdatePendingPath, req.outPath)) {
            out.ok = false;
            out.error = std::string("Failed to record pending update (") + kUpdatePendingPath + ")";
            out.errorInfo = romm::classifyError(out.error, romm::ErrorCategory::Filesystem);
            return out;
        }

        out.ok = true;
        return out;
    });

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

        // Updater storage lives under the download cache root to keep /switch tidy.
        // We also keep a fixed pending pointer file under /switch/romm_switch_client/.
        {
            const std::string updateDir = romm::computeUpdateDirFromDownloadDir(config.downloadDir);
            romm::ensureDirectory(updateDir);
            const std::string defaultStagedPath = romm::defaultStagedUpdatePath(updateDir);
            const std::string bakPath = romm::defaultBackupPath(updateDir);

            std::string pending;
            bool pendingOk = romm::readTextFileTrim(kUpdatePendingPath, pending) && !pending.empty();
            const std::string effectiveStagedPath = pendingOk ? pending : defaultStagedPath;
            bool stagedExists = romm::fileExists(effectiveStagedPath);

            std::lock_guard<std::mutex> lock(status.mutex);
            status.updateStagedPath = effectiveStagedPath;
            status.updateDownloaded = pendingOk || stagedExists;
            status.updateStatus =
                status.updateDownloaded ? "Update staged; restart app to apply." : status.updateStatus;
            // Reuse fields to show where backups live; helps debugging.
            if (status.updateDownloaded) {
                status.updateAssetName =
                    status.updateAssetName.empty() ? "romm-switch-client.nro" : status.updateAssetName;
            }
            (void)bakPath;
        }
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
        if (auto probe = diagProbeJobs.pollResult()) {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (probe->generation == status.diagnosticsProbeGeneration) {
                status.diagnosticsProbeInFlight = false;
                status.diagnosticsServerReachableKnown = true;
                status.diagnosticsServerReachable = probe->ok;
                status.diagnosticsLastProbeMs = SDL_GetTicks();
                status.diagnosticsLastProbeDetail =
                    probe->ok ? probe->detail
                              : probe->detail + " (" + romm::errorCodeLabel(probe->errorInfo.code) + ")";
            }
        }
        if (auto upd = updateCheckJobs.pollResult()) {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (upd->generation == updateCheckGenSubmitted) {
                status.updateCheckInFlight = false;
                status.updateChecked = upd->ok;
                status.updateError.clear();
                status.updateStatus.clear();
                if (!upd->ok) {
                    status.updateError = upd->error.empty() ? "Update check failed." : upd->error;
                    status.updateStatus = "Press A to retry.";
                } else {
                    status.updateLatestTag = upd->release.tagName;
                    status.updateLatestName = upd->release.name;
                    status.updateLatestPublishedAt = upd->release.publishedAt;
                    status.updateReleaseHtmlUrl = upd->release.htmlUrl;
                    status.updateAssetName = upd->asset.name;
                    status.updateAssetUrl = upd->asset.downloadUrl;
                    status.updateAssetSizeBytes = upd->asset.sizeBytes;
                    status.updateAssetSha256 = upd->asset.sha256;
                    status.updateAvailable = upd->updateAvailable;
                    status.updateStatus = upd->updateAvailable ? "Update available." : "Up to date.";
                }
            }
        }
        if (auto dl = updateDownloadJobs.pollResult()) {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (dl->generation == updateDownloadGenSubmitted) {
                status.updateDownloadInFlight = false;
                status.updateError.clear();
                if (!dl->ok) {
                    status.updateDownloaded = false;
                    status.updateError = dl->error.empty() ? "Update download failed." : dl->error;
                    status.updateStatus = "Download failed. Press X to retry.";
                } else {
                    status.updateDownloaded = true;
                    status.updateStatus = "Download complete. Restart app to apply.";
                }
            }
        }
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
        auto recomputeTotals = [&]() {
            std::lock_guard<std::mutex> lock(status.mutex);
            uint64_t remaining = 0;
            // Include current download remainder if active.
            if (status.downloadWorkerRunning.load()) {
                uint64_t curSize = status.currentDownloadSize.load();
                uint64_t curDone = status.currentDownloadedBytes.load();
                if (curSize > curDone) {
                    remaining += (curSize - curDone);
                }
            }
            for (const auto& q : status.downloadQueue) {
                remaining += q.bundle.totalSize();
            }
            uint64_t already = status.totalDownloadedBytes.load();
            status.totalDownloadBytes.store(already + remaining);
        };
        auto enqueueEnrichedRom = [&](romm::Game enriched) {
            romm::DownloadBundle bundle = romm::buildBundleFromGame(enriched, status.platformPrefs);
            if (!bundle.files.empty()) {
                enriched.sizeBytes = bundle.totalSize();
            }
            if (!romm::canEnqueueGame(status, enriched)) {
                romm::logLine("ROM already queued this session: " + enriched.title);
                renderState.traceNextFrames(4);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(status.mutex);
                for (auto& rg : status.roms) {
                    if (rg.id == enriched.id) {
                        rg = enriched;
                        break;
                    }
                }
                for (auto& mg : status.romsAll) {
                    if (mg.id == enriched.id) {
                        mg = enriched;
                        break;
                    }
                }
                romm::QueueItem qi;
                qi.game = enriched;
                qi.bundle = bundle;
                qi.state = romm::QueueState::Pending;
                status.downloadQueue.push_back(std::move(qi));
                status.downloadQueueRevision++;
                if (romm::romFilterNeedsQueueState(status.romFilter)) {
                    romm::rebuildVisibleRomsLocked(app, false);
                } else {
                    status.romsRevision++;
                }
                status.selectedQueueIndex = 0;
                status.queueReorderActive = false;
                status.downloadCompleted = false; // new work pending, clear stale banner
                status.prevQueueView = Status::View::DETAIL;
                status.currentView = Status::View::QUEUE;
            }
            recomputeTotals();
            persistQueueState();
            romm::logLine("Queued ROM: " + enriched.title +
                          " | Queue size=" + std::to_string(status.downloadQueue.size()));
            renderState.traceNextFrames(8);
            viewChangedThisFrame = true;
        };
        if (auto enrichedResult = enrichJobs.pollResult()) {
            if (enrichedResult->generation == enrichGeneration) {
                enrichInFlight = false;
                {
                    std::lock_guard<std::mutex> lock(status.mutex);
                    status.netBusy = false;
                    status.netBusyWhat.clear();
                }
                if (!enrichedResult->ok) {
                    std::lock_guard<std::mutex> lock(status.mutex);
                    status.currentView = Status::View::ERROR;
                    status.lastError = enrichedResult->error;
                    status.lastErrorInfo = enrichedResult->info.code == romm::ErrorCode::None
                                               ? romm::classifyError(enrichedResult->error, romm::ErrorCategory::Data)
                                               : enrichedResult->info;
                    romm::logLine("Failed to enrich ROM with files: " + enrichedResult->error);
                } else {
                    enqueueEnrichedRom(std::move(enrichedResult->game));
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock(status.mutex);
            if (!status.workerEvents.empty()) {
                for (const auto& ev : status.workerEvents) {
                    if (ev.type == romm::WorkerEventType::DownloadFailureState) {
                        status.lastDownloadFailed.store(ev.failed);
                        status.lastDownloadError = ev.message;
                    } else if (ev.type == romm::WorkerEventType::DownloadCompletion) {
                        status.downloadCompleted = true;
                    }
                }
                status.workerEvents.clear();
                status.workerEventsRevision++;
            }
        }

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
                        submitUpdateCheck();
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
                        int sel = -1;
                        {
                            std::lock_guard<std::mutex> lock(status.mutex);
                            if (status.selectedRomIndex >= 0 && status.selectedRomIndex < (int)status.roms.size()) {
                                sel = status.selectedRomIndex;
                            }
                        }
                        if (sel >= 0 && !enrichInFlight) {
                            EnrichRequest req;
                            {
                                std::lock_guard<std::mutex> lock(status.mutex);
                                req.game = status.roms[sel];
                                status.netBusy = true;
                                status.netBusyWhat = "Fetching file list...";
                                status.netBusySinceMs = SDL_GetTicks();
                            }
                            req.config = session.snapshot();
                            req.generation = ++enrichGeneration;
                            enrichInFlight = true;
                            enrichJobs.submit(std::move(req));
                        }
                    } else if (currentView == Status::View::DIAGNOSTICS) {
                        exportDiagnosticsSummary();
                        if (!diagProbeJobs.busy()) {
                            submitDiagnosticsProbe();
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
                        bool didDelete = false;
                        std::string deletedTitle;
                        {
                            std::lock_guard<std::mutex> lock(status.mutex);
                            if (status.currentView == Status::View::QUEUE && status.queueReorderActive) {
                                int idx = status.selectedQueueIndex;
                                if (idx >= 0 && idx < (int)status.downloadQueue.size()) {
                                    const auto& qi = status.downloadQueue[(size_t)idx];
                                    if (qi.state == romm::QueueState::Pending) {
                                        deletedTitle = qi.game.title;
                                        status.downloadQueue.erase(status.downloadQueue.begin() + idx);
                                        status.downloadQueueRevision++;
                                        status.queueReorderActive = false;
                                        if (status.selectedQueueIndex >= (int)status.downloadQueue.size()) {
                                            status.selectedQueueIndex =
                                                status.downloadQueue.empty() ? 0 : (int)status.downloadQueue.size() - 1;
                                        }
                                        didDelete = true;
                                    } else {
                                        romm::logLine("Queue delete ignored (only pending items can be removed).");
                                    }
                                }
                            }
                        }
                        if (didDelete) {
                            recomputeTotals();
                            persistQueueState();
                            romm::logLine("Removed from queue: " + deletedTitle);
                        }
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
                        submitDiagnosticsProbe();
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
                        submitUpdateDownload();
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
    enrichJobs.stop();
    diagProbeJobs.stop();
    // Stop updater workers explicitly before tearing down sockets/NIFM.
    updateCheckJobs.stop();
    updateDownloadJobs.stop();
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
