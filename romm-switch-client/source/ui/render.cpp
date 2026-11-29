#include "romm/ui/render.hpp"

#include "romm/logger.hpp"
#include "romm/text.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/views.hpp"

#include <switch.h>

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace romm::ui {

namespace {

constexpr size_t kRecentFailuresShown = 3;
constexpr Uint32 kThrobberDelayMs = 2000; // show the busy spinner only for slow requests
constexpr Uint32 kThrobberFrameMs = 150;
// The header's right-hand text is placed using a 12 px per character estimate and kept clear
// of the system's own battery and clock overlay.
constexpr int kHeaderCharWidth = 12;
constexpr int kHeaderRightPadding = 72;
constexpr int kThrobberGap = 24;

struct ViewPalette {
    SDL_Color background;
    SDL_Color headerBar;
    SDL_Color footerBar{12, 12, 18, 255};
};

ViewPalette paletteFor(Status::View view, bool burnInMode) {
    switch (view) {
        case Status::View::PLATFORMS:
            return {{6, 46, 112, 255}, {38, 108, 200, 255}};
        case Status::View::ROMS:
            return {{0, 70, 96, 255}, {20, 142, 186, 255}};
        case Status::View::DETAIL:
            return {{12, 26, 72, 255}, {54, 110, 210, 255}};
        case Status::View::QUEUE:
            return {{52, 26, 88, 255}, {120, 72, 180, 255}};
        case Status::View::DOWNLOADING:
            if (burnInMode) {
                return {{0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}};
            }
            return {{90, 60, 0, 255}, {140, 100, 20, 255}};
        case Status::View::ERROR:
            return {{90, 0, 0, 255}, {150, 20, 20, 255}};
        case Status::View::ACCOUNT:
        case Status::View::DIAGNOSTICS:
            return {{30, 70, 40, 255}, {40, 120, 70, 255}};
        case Status::View::UPDATER:
            return {{16, 20, 70, 255}, {50, 70, 170, 255}};
    }
    return {{0, 0, 0, 255}, {40, 80, 140, 255}};
}

// Index of the first list row to draw so that the selected row stays on screen.
size_t firstVisibleRow(size_t count, int selected, size_t rows) {
    const int sel = clampSelection(selected, count);
    return (count > rows && static_cast<size_t>(sel) >= rows) ? static_cast<size_t>(sel) - rows + 1 : 0;
}

void copyVisibleRomRows(const Status& status, ScreenSnapshot& snap) {
    if (snap.view == Status::View::ROMS) {
        const size_t rows = std::min(status.roms.size(), kMaxListRows);
        snap.romsStart = firstVisibleRow(status.roms.size(), status.selectedRomIndex, kMaxListRows);
        snap.romsVisible.assign(status.roms.begin() + snap.romsStart, status.roms.begin() + snap.romsStart + rows);
    } else if (snap.view == Status::View::DETAIL && !status.roms.empty()) {
        const int sel = clampSelection(status.selectedRomIndex, status.roms.size());
        snap.romsStart = static_cast<size_t>(sel);
        snap.romsVisible.assign(1, status.roms[snap.romsStart]);
    }
}

void copyVisibleQueueRows(const Status& status, ScreenSnapshot& snap) {
    if (snap.view != Status::View::QUEUE && snap.view != Status::View::DOWNLOADING) {
        return;
    }
    const size_t rows = std::min(status.downloadQueue.size(), kMaxListRows);
    snap.queueStart = firstVisibleRow(status.downloadQueue.size(), status.selectedQueueIndex, kMaxListRows);
    snap.queueVisible.assign(status.downloadQueue.begin() + snap.queueStart,
                             status.downloadQueue.begin() + snap.queueStart + rows);
    // Summing sizes under the lock is cheap and saves copying the whole queue.
    for (const auto& item : status.downloadQueue) {
        const uint64_t bundleBytes = item.bundle.totalSize();
        snap.queueTotalBytes += bundleBytes > 0 ? bundleBytes : item.game.sizeBytes;
    }
}

void collectRecentFailures(const Status& status, ScreenSnapshot& snap) {
    for (auto it = status.downloadHistory.rbegin(); it != status.downloadHistory.rend(); ++it) {
        if (it->state != QueueState::Failed && it->state != QueueState::Cancelled) {
            continue;
        }
        snap.failedHistoryCount++;
        if (snap.recentFailed.size() < kRecentFailuresShown) {
            snap.recentFailed.push_back(*it);
        }
    }
    std::reverse(snap.recentFailed.begin(), snap.recentFailed.end());
}

// Queue and history copied out of Status so the badge index can be rebuilt without the lock.
struct QueueStateSource {
    bool stale{false};
    std::vector<QueueItem> queue;
    std::vector<QueueItem> history;
    uint64_t queueRevision{0};
    uint64_t historyRevision{0};
};

ScreenSnapshot captureSnapshot(const Status& status, const QueueStateIndex& index, QueueStateSource& source) {
    ScreenSnapshot snap;
    std::lock_guard<std::mutex> guard(status.mutex);
    snap.view = status.currentView;
    snap.platforms = status.platforms; // a few dozen entries at most
    snap.romsRevision = status.romsRevision;
    snap.romsCount = status.roms.size();
    snap.queueCount = status.downloadQueue.size();
    snap.downloadQueueRevision = status.downloadQueueRevision;
    snap.downloadHistoryRevision = status.downloadHistoryRevision;
    snap.historyCount = status.downloadHistory.size();
    snap.selectedPlatformIndex = status.selectedPlatformIndex;
    snap.selectedRomIndex = status.selectedRomIndex;
    snap.selectedQueueIndex = status.selectedQueueIndex;
    snap.currentPlatformName = status.currentPlatformName;
    snap.romSearchQuery = status.romSearchQuery;
    snap.romFilter = status.romFilter;
    snap.romSort = status.romSort;
    snap.downloadCompleted = status.downloadCompleted;
    snap.downloadWorkerRunning = status.downloadWorkerRunning.load();
    snap.waitingForNetwork = status.waitingForNetwork.load();
    snap.appletMode = status.appletMode;
    snap.lastDownloadFailed = status.lastDownloadFailed.load();
    snap.lastDownloadError = status.lastDownloadError;
    snap.currentDownloadTitle = status.currentDownloadTitle;
    snap.currentDownloadIndex = status.currentDownloadIndex.load();
    snap.currentDownloadFileCount = static_cast<int>(status.currentDownloadFileCount.load());
    snap.totalDownloadBytes = status.totalDownloadBytes.load();
    snap.totalDownloadedBytes = status.totalDownloadedBytes.load();
    snap.currentDownloadSize = status.currentDownloadSize.load();
    snap.currentDownloadedBytes = status.currentDownloadedBytes.load();
    snap.netBusy = status.netBusy.load();
    snap.netBusySinceMs = status.netBusySinceMs.load();
    snap.lastError = status.lastError;
    snap.lastErrorInfo = status.lastErrorInfo;
    snap.lastSpeedMBps = status.lastSpeedMBps;
    snap.queueReorderActive = status.queueReorderActive;
    snap.burnInMode = status.burnInMode;
    snap.diagnosticsServerReachableKnown = status.diagnosticsServerReachableKnown;
    snap.diagnosticsServerReachable = status.diagnosticsServerReachable;
    snap.diagnosticsProbeInFlight = status.diagnosticsProbeInFlight;
    snap.diagnosticsLastProbeDetail = status.diagnosticsLastProbeDetail;
    snap.updateCheckInFlight = status.updateCheckInFlight;
    snap.updateChecked = status.updateChecked;
    snap.updateAvailable = status.updateAvailable;
    snap.updateLatestTag = status.updateLatestTag;
    snap.updateLatestName = status.updateLatestName;
    snap.updateLatestPublishedAt = status.updateLatestPublishedAt;
    snap.updateAssetName = status.updateAssetName;
    snap.updateAssetSizeBytes = status.updateAssetSizeBytes;
    snap.updateDownloadInFlight = status.updateDownloadInFlight;
    snap.updateDownloaded = status.updateDownloaded;
    snap.updateStagedPath = status.updateStagedPath;
    snap.updateStatus = status.updateStatus;
    snap.updateError = status.updateError;

    copyVisibleRomRows(status, snap);
    copyVisibleQueueRows(status, snap);

    if (snap.downloadQueueRevision != index.queueRevision || snap.downloadHistoryRevision != index.historyRevision) {
        source.stale = true;
        source.queue = status.downloadQueue;
        source.history = status.downloadHistory;
        source.queueRevision = snap.downloadQueueRevision;
        source.historyRevision = snap.downloadHistoryRevision;
    }

    collectRecentFailures(status, snap);
    return snap;
}

void rebuildQueueStateIndex(QueueStateSource& source, QueueStateIndex& index) {
    std::unordered_map<std::string, QueueState> byGameId;
    byGameId.reserve(source.queue.size() + source.history.size());
    for (const auto& item : source.history) {
        if (item.state == QueueState::Failed || item.state == QueueState::Completed ||
            item.state == QueueState::Resumable || item.state == QueueState::Cancelled ||
            item.state == QueueState::Finalizing) {
            byGameId[item.game.id] = item.state;
        }
    }
    for (const auto& item : source.queue) {
        byGameId[item.game.id] = item.state; // the live queue wins over history
    }
    index.byGameId.swap(byGameId);
    index.queueRevision = source.queueRevision;
    index.historyRevision = source.historyRevision;
}

void logViewChanges(const ScreenSnapshot& snap, RenderState& state) {
    if (state.viewTraceFrames > 0) {
        logDebug("Render trace view=" + std::string(viewName(snap.view)) + " selP=" +
                     std::to_string(snap.selectedPlatformIndex) + " selR=" + std::to_string(snap.selectedRomIndex) +
                     " selQ=" + std::to_string(snap.selectedQueueIndex),
                 "UI");
        state.viewTraceFrames--;
    }
    if (snap.view == state.lastLoggedView) {
        return;
    }
    logLine(std::string("View: ") + viewName(snap.view));
    switch (snap.view) {
        case Status::View::ROMS:
            state.romListTraceFrames = 3;
            break;
        case Status::View::DETAIL:
        case Status::View::QUEUE:
            state.romListTraceFrames = 2;
            break;
        default:
            break;
    }
    state.lastLoggedView = snap.view;
}

// "12:34  87%", refreshed once a second so the psm service is not queried every frame.
const std::string& clockAndBattery(RenderState& state) {
    const time_t nowSec = time(nullptr);
    if (nowSec == state.clockSecond) {
        return state.clockText;
    }
    state.clockSecond = nowSec;
    char buf[16]{};
    struct tm tm{};
    localtime_r(&nowSec, &tm);
    std::snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    u32 battery = 0;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&battery))) {
        std::ostringstream oss;
        oss << buf << "  " << battery << "%";
        state.clockText = oss.str();
    } else {
        state.clockText = buf;
    }
    return state.clockText;
}

// Right side of the header: the startup speed test result (if any) and the clock.
std::string headerStatusText(const ScreenSnapshot& snap, RenderState& state) {
    // lastSpeedMBps is -1 while the speed test runs and -2 when it failed.
    std::string text;
    if (snap.lastSpeedMBps > 0.05) {
        std::ostringstream oss;
        oss << "SPD:" << std::fixed << std::setprecision(1) << snap.lastSpeedMBps << " MB/s";
        text = oss.str() + "  ";
    } else if (snap.lastSpeedMBps < 0.0) {
        text = snap.lastSpeedMBps == -2.0 ? "SPD:err  " : "SPD:...  ";
    }
    return text + clockAndBattery(state);
}

void drawHeaderBar(SDL_Renderer* renderer, SDL_Color barColor, const std::string& left, const std::string& right,
                   bool showThrobber) {
    fillRect(renderer, SDL_Rect{0, 0, kScreenWidth, kHeaderHeight}, SDL_Color{barColor.r, barColor.g, barColor.b, 255});
    drawText(renderer, kTextMargin, kBarTextY, left, kWhite);
    if (right.empty()) {
        return;
    }
    const int rightWidth = static_cast<int>(right.size()) * kHeaderCharWidth;
    const int rightX = std::max(kTextMargin, kScreenWidth - kHeaderRightPadding - rightWidth);
    drawText(renderer, rightX, kBarTextY, right, kWhite);
    if (!showThrobber) {
        return;
    }
    static const char* const kFrames[] = {"|", "/", "-", "\\"};
    const std::string throbber = std::string("[") + kFrames[(SDL_GetTicks() / kThrobberFrameMs) % 4] + "]";
    // Sit in the gap between the title and the right-hand text without touching the title.
    const int throbberWidth = static_cast<int>(throbber.size()) * kHeaderCharWidth;
    const int titleEnd = kTextMargin + static_cast<int>(left.size()) * kHeaderCharWidth;
    const int throbberX = std::max(titleEnd + kThrobberGap, rightX - kThrobberGap - throbberWidth);
    drawText(renderer, throbberX, kBarTextY, throbber, kWhite);
}

void drawFooterBar(SDL_Renderer* renderer, SDL_Color barColor, const ViewChrome& chrome) {
    const int textY = kScreenHeight - kFooterTextInset;
    fillRect(renderer, SDL_Rect{0, kScreenHeight - kFooterHeight, kScreenWidth, kFooterHeight},
             SDL_Color{barColor.r, barColor.g, barColor.b, 255});
    drawText(renderer, kTextMargin, textY, chrome.controls, kHintColor);
    if (chrome.footerStatus) {
        constexpr int kLabelX = 960;
        constexpr int kValueX = kLabelX + 110; // room for the longest state name
        drawText(renderer, kLabelX, textY, "Status:", kHintColor);
        drawText(renderer, kValueX, textY, *chrome.footerStatus, kHintColor);
    }
}

void drawViewBody(const FrameContext& frame, ViewChrome& chrome) {
    switch (frame.snap.view) {
        case Status::View::PLATFORMS:
            drawPlatformsView(frame, chrome);
            break;
        case Status::View::ROMS:
            drawRomListView(frame, chrome);
            break;
        case Status::View::DETAIL:
            drawDetailView(frame, chrome);
            break;
        case Status::View::QUEUE:
            drawQueueView(frame, chrome);
            break;
        case Status::View::DOWNLOADING:
            drawDownloadingView(frame, chrome);
            break;
        case Status::View::DIAGNOSTICS:
            drawDiagnosticsView(frame, chrome);
            break;
        case Status::View::ACCOUNT:
            drawAccountView(frame, chrome);
            break;
        case Status::View::UPDATER:
            drawUpdaterView(frame, chrome);
            break;
        case Status::View::ERROR:
            drawErrorView(frame, chrome);
            break;
    }
}

} // namespace

void fillRect(SDL_Renderer* renderer, const SDL_Rect& rect, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    SDL_RenderFillRect(renderer, &rect);
}

SDL_Rect drawInfoPanel(SDL_Renderer* renderer, SDL_Color fill) {
    const SDL_Rect panel{64, 96, kScreenWidth - 128, kScreenHeight - 96 - 64 - 48};
    fillRect(renderer, panel, fill);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 90);
    SDL_RenderDrawRect(renderer, &panel);
    return panel;
}

std::string fitText(const std::string& text, size_t maxChars) {
    std::string clean = foldUtf8ToAscii(text, true);
    if (clean.size() <= maxChars) {
        return clean;
    }
    return clean.substr(0, maxChars) + "...";
}

std::string fitTextTight(const std::string& text, double maxUnits) {
    std::string out;
    double units = 0.0;
    for (char c : foldUtf8ToAscii(text, true)) {
        const double width = (c == ' ') ? 0.5 : 1.0;
        if (units + width > maxUnits) {
            return out + "...";
        }
        out.push_back(c);
        units += width;
    }
    return out;
}

int clampSelection(int index, size_t count) {
    if (index < 0 || count == 0) {
        return 0;
    }
    return std::min(index, static_cast<int>(count) - 1);
}

const char* viewName(Status::View view) {
    switch (view) {
        case Status::View::PLATFORMS:
            return "PLATFORMS";
        case Status::View::ROMS:
            return "ROMS";
        case Status::View::DETAIL:
            return "DETAIL";
        case Status::View::QUEUE:
            return "QUEUE";
        case Status::View::DOWNLOADING:
            return "DOWNLOADING";
        case Status::View::ERROR:
            return "ERROR";
        case Status::View::DIAGNOSTICS:
            return "DIAGNOSTICS";
        case Status::View::UPDATER:
            return "UPDATER";
        case Status::View::ACCOUNT:
            return "ACCOUNT";
    }
    return "UNKNOWN";
}

void renderFrame(SDL_Renderer* renderer, const Status& status, const Config& config, const AccountSnapshot& account,
                 RenderState& state) {
    if (!renderer) {
        return;
    }

    QueueStateSource queueSource;
    const ScreenSnapshot snap = captureSnapshot(status, state.queueStates, queueSource);
    if (queueSource.stale) {
        rebuildQueueStateIndex(queueSource, state.queueStates);
    }
    logViewChanges(snap, state);

    const FrameContext frame{renderer, snap, config, account, state};
    const ViewPalette palette = paletteFor(snap.view, snap.burnInMode);
    SDL_SetRenderDrawColor(renderer, palette.background.r, palette.background.g, palette.background.b, 255);
    SDL_RenderClear(renderer);

    const std::string headerRight = headerStatusText(snap, state);
    if (snap.view == Status::View::DOWNLOADING && snap.burnInMode) {
        drawBurnInScreen(frame);
        SDL_RenderPresent(renderer);
        return;
    }

    ViewChrome chrome;
    drawViewBody(frame, chrome);

    if (chrome.controls != state.lastLoggedControls) {
        logDebug("Controls slug: " + chrome.controls, "UI");
        state.lastLoggedControls = chrome.controls;
    }

    if (!chrome.header.empty()) {
        const Uint32 nowMs = SDL_GetTicks();
        const bool showThrobber =
            snap.netBusy && nowMs >= snap.netBusySinceMs && (nowMs - snap.netBusySinceMs) >= kThrobberDelayMs;
        drawHeaderBar(renderer, palette.headerBar, chrome.header, headerRight, showThrobber);
    }
    if (!chrome.controls.empty()) {
        drawFooterBar(renderer, palette.footerBar, chrome);
    }
    SDL_RenderPresent(renderer);
}

} // namespace romm::ui
