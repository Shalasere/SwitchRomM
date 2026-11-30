#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/text.hpp"
#include "romm/ui/font.hpp"
#include "romm/util.hpp"
#include "romm/ui/views.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace romm::ui {

namespace {

constexpr int kRowHeight = 26;
constexpr int kListTop = 64;
constexpr int kMinPanelHeight = 260;
constexpr int kMaxPanelHeight = kScreenHeight - 64 - 60;
constexpr int kBadgeRadius = 7;
constexpr auto kCompletedCacheTtl = std::chrono::seconds(5);

const char* stateLabel(const std::optional<QueueState>& state) {
    if (!state) {
        return "not queued";
    }
    switch (*state) {
        case QueueState::Pending:
            return "queued";
        case QueueState::Downloading:
            return "downloading";
        case QueueState::Finalizing:
            return "finalizing";
        case QueueState::Completed:
            return "completed";
        case QueueState::Resumable:
            return "resumable";
        case QueueState::Failed:
            return "failed";
        case QueueState::Cancelled:
            return "cancelled";
    }
    return "unknown";
}

SDL_Color badgeColor(QueueState state) {
    switch (state) {
        case QueueState::Pending:
            return {140, 140, 140, 255}; // grey: queued
        case QueueState::Downloading:
            return {230, 230, 230, 255}; // white: downloading now
        case QueueState::Finalizing:
            return {200, 200, 120, 255}; // yellow: moving files into place
        case QueueState::Completed:
            return {50, 200, 110, 255}; // green: on the SD card
        case QueueState::Resumable:
            return {230, 150, 60, 255}; // orange: can resume
        case QueueState::Failed:
            return {220, 70, 70, 255}; // red: failed
        case QueueState::Cancelled:
            return {255, 180, 80, 255}; // amber: cancelled by the user
    }
    return {100, 100, 100, 180};
}

void drawFilledCircle(SDL_Renderer* renderer, int cx, int cy, int radius, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    for (int dy = -radius; dy <= radius; ++dy) {
        const int dx = static_cast<int>(std::sqrt(static_cast<double>(radius * radius - dy * dy)));
        SDL_RenderDrawLine(renderer, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

// Midpoint circle algorithm.
void drawCircleOutline(SDL_Renderer* renderer, int cx, int cy, int radius, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    int x = radius;
    int y = 0;
    int err = 0;
    while (x >= y) {
        SDL_RenderDrawPoint(renderer, cx + x, cy + y);
        SDL_RenderDrawPoint(renderer, cx + y, cy + x);
        SDL_RenderDrawPoint(renderer, cx - y, cy + x);
        SDL_RenderDrawPoint(renderer, cx - x, cy + y);
        SDL_RenderDrawPoint(renderer, cx - x, cy - y);
        SDL_RenderDrawPoint(renderer, cx - y, cy - x);
        SDL_RenderDrawPoint(renderer, cx + y, cy - x);
        SDL_RenderDrawPoint(renderer, cx + x, cy - y);
        if (err <= 0) {
            ++y;
            err += 2 * y + 1;
        }
        if (err > 0) {
            --x;
            err -= 2 * x + 1;
        }
    }
}

// Status dot at the end of each row: a hollow ring when the ROM was never queued.
void drawStateBadge(SDL_Renderer* renderer, const std::optional<QueueState>& state, int x, int y) {
    const int cx = x + kBadgeRadius;
    const int cy = y + kBadgeRadius;
    drawCircleOutline(renderer, cx, cy, kBadgeRadius, SDL_Color{0, 0, 0, 220});
    if (!state) {
        drawCircleOutline(renderer, cx, cy, kBadgeRadius - 2, SDL_Color{100, 100, 100, 180});
        return;
    }
    drawFilledCircle(renderer, cx, cy, kBadgeRadius - 2, badgeColor(*state));
}

bool isCompletedOnDiskCached(const Game& game, const Config& config, CompletedOnDiskCache& cache) {
    const std::string& key = !game.id.empty() ? game.id : game.fsName;
    if (key.empty()) {
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    auto it = cache.byKey.find(key);
    if (it != cache.byKey.end() && now - it->second.checkedAt < kCompletedCacheTtl) {
        return it->second.completed;
    }
    const bool completed = isGameCompletedOnDisk(game, config);
    cache.byKey[key] = CompletedOnDiskCache::Entry{completed, now};
    return completed;
}

// A ROM already on the SD card shows as completed even if the queue history says otherwise.
std::optional<QueueState> displayedState(const Game& game, const FrameContext& frame) {
    if (isCompletedOnDiskCached(game, frame.config, frame.state.completedOnDisk)) {
        return QueueState::Completed;
    }
    const auto& states = frame.state.queueStates.byGameId;
    if (auto it = states.find(game.id); it != states.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::string romListHeader(const ScreenSnapshot& snap, int selectedPlatform) {
    std::string platformName = snap.currentPlatformName;
    if (platformName.empty() && !snap.platforms.empty()) {
        platformName = snap.platforms[static_cast<size_t>(selectedPlatform)].name;
    }
    const std::string platformLabel = platformName.empty() ? std::string() : fitText(platformName, 252);
    std::string header = "ROMS ";
    if (!platformLabel.empty()) {
        header += "[" + platformLabel + "] ";
    }
    header += "Count: " + std::to_string(snap.romsCount);
    header += "  Filter: " + std::string(romFilterLabel(snap.romFilter));
    header += "  Sort: " + std::string(romSortLabel(snap.romSort));
    if (!snap.romSearchQuery.empty()) {
        header += "  Search: " + fitText(snap.romSearchQuery, 168);
    }
    return header;
}

void logFirstRowsAfterNavigation(const ScreenSnapshot& snap, int selected, RenderState& state) {
    if (state.romListTraceFrames <= 0) {
        return;
    }
    logDebug("Render ROMS dbg: count=" + std::to_string(snap.romsCount) +
                 " showing=" + std::to_string(snap.romsVisible.size()) + " start=" + std::to_string(snap.romsStart) +
                 " sel=" + std::to_string(selected),
             "UI");
    if (!snap.romsVisible.empty()) {
        logDebug(" ROM[v0]=" + util::ellipsize(snap.romsVisible[0].title, 60), "UI");
    }
    state.romListTraceFrames--;
}

} // namespace

void drawRomListView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    CompletedOnDiskCache& completed = frame.state.completedOnDisk;
    if (completed.romsRevision != snap.romsRevision) {
        completed.byKey.clear(); // the list changed, so earlier answers may be for other ROMs
        completed.romsRevision = snap.romsRevision;
    }
    const int selected = clampSelection(snap.selectedRomIndex, snap.romsCount);
    const size_t rows = snap.romsVisible.size();

    chrome.header = romListHeader(snap, clampSelection(snap.selectedPlatformIndex, snap.platforms.size()));
    chrome.controls = "A=details B=back Y=queue Minus=search DPad L/R=filter/sort";
    logFirstRowsAfterNavigation(snap, selected, frame.state);

    const int panelHeight = std::clamp(static_cast<int>(rows) * kRowHeight + 60, kMinPanelHeight, kMaxPanelHeight);
    fillRect(renderer, SDL_Rect{48, kListTop, 1040, panelHeight}, SDL_Color{12, 90, 120, 180});
    if (snap.romsCount == 0) {
        drawText(renderer, 64, 96, snap.netBusy ? "Loading ROM list..." : "No ROMs found for this platform.", kWhite);
    }

    // The footer shows the selected ROM's download state; the badges show it for every row.
    std::optional<QueueState> selectedState;
    if (rows > 0) {
        const size_t selectedRow = static_cast<size_t>(selected);
        const bool onScreen = selectedRow >= snap.romsStart && selectedRow < snap.romsStart + rows;
        selectedState = displayedState(snap.romsVisible[onScreen ? selectedRow - snap.romsStart : 0], frame);
    }
    chrome.footerStatus = stateLabel(selectedState);

    for (size_t i = 0; i < rows; ++i) {
        const Game& game = snap.romsVisible[i];
        const SDL_Rect row{64, kListTop + 24 + static_cast<int>(i) * kRowHeight, 1008, 22};
        const bool isSelected = static_cast<int>(snap.romsStart + i) == selected;
        fillRect(renderer, row, isSelected ? SDL_Color{80, 150, 240, 255} : SDL_Color{34, 90, 140, 200});
        // TODO(UI): switch long titles to a scrolling marquee instead of hard ellipsis.
        constexpr int kSizeColumn = 760; // the size starts here
        drawText(renderer, row.x + 12, row.y + 4, fitText(game.title, kSizeColumn - 30), kWhite);
        drawText(renderer, row.x + kSizeColumn, row.y + 4, humanSize(game.sizeBytes), kWhite);
        drawStateBadge(renderer, displayedState(game, frame), row.x + 930, row.y + 4);
    }
}

} // namespace romm::ui
