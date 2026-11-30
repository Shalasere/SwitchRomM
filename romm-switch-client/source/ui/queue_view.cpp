#include "romm/text.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

#include <algorithm>

namespace romm::ui {

namespace {

// Recent failures run across the queue panel (x 64 to 1072).
constexpr int kFailureLineWidth = 1000;

constexpr int kRowHeight = 26;
constexpr int kListTop = 96;
constexpr int kMinPanelHeight = 200;
constexpr int kMaxPanelHeight = kScreenHeight - kListTop - 60;
constexpr int kTextLineHeight = 24;

const char* queueStateName(QueueState state) {
    switch (state) {
        case QueueState::Pending:
            return "pending";
        case QueueState::Downloading:
            return "downloading";
        case QueueState::Finalizing:
            return "finalizing";
        case QueueState::Completed:
            return "done";
        case QueueState::Resumable:
            return "resumable";
        case QueueState::Failed:
            return "failed";
        case QueueState::Cancelled:
            return "cancelled";
    }
    return "";
}

bool showsErrorLine(const QueueItem& item) {
    const bool interrupted =
        item.state == QueueState::Failed || item.state == QueueState::Resumable || item.state == QueueState::Cancelled;
    return interrupted && !item.error.empty();
}

std::string queueControls(const ScreenSnapshot& snap) {
    if (snap.queueReorderActive) {
        return snap.download.running ? "DPad=move A=drop B=drop Minus=delete X=view downloading Plus=exit"
                                     : "DPad=move A=drop B=drop Minus=delete X=start downloads Plus=exit";
    }
    return snap.download.running ? "A=select DPad=scroll X=view downloading B=back Plus=exit"
                                 : "A=select DPad=scroll X=start downloads B=back Plus=exit";
}

// With nothing queued, say why and list the last few failures so they are not lost.
void drawEmptyQueueMessage(const FrameContext& frame) {
    SDL_Renderer* renderer = frame.renderer;
    const ScreenSnapshot& snap = frame.snap;
    drawText(renderer, 64, 120,
             snap.download.completed ? "All downloads complete."
                                     : buttonText(frame, "Queue empty. Press A in detail to add."),
             kWhite);
    if (snap.recentFailed.empty()) {
        return;
    }
    int y = 152;
    drawText(renderer, 64, y, "Recent failures:", SDL_Color{255, 210, 210, 255});
    y += kTextLineHeight;
    for (const auto& item : snap.recentFailed) {
        drawText(renderer, 64, y,
                 fitText(item.game.title + (item.error.empty() ? "" : (": " + item.error)), kFailureLineWidth),
                 kFailureColor);
        y += kTextLineHeight;
    }
}

void drawQueueRow(SDL_Renderer* renderer, const QueueItem& item, const SDL_Rect& row, bool selected) {
    fillRect(renderer, row, selected ? SDL_Color{150, 110, 230, 255} : SDL_Color{110, 70, 180, 200});
    constexpr int kSizeColumn = 680; // the size and state start here
    drawText(renderer, row.x + 10, row.y + 4, fitText(item.game.title, kSizeColumn - 26), kWhite);
    const uint64_t bundleBytes = item.bundle.totalSize();
    const uint64_t bytes = bundleBytes > 0 ? bundleBytes : item.game.sizeBytes;
    drawText(renderer, row.x + kSizeColumn, row.y + 4, humanSize(bytes) + " " + queueStateName(item.state), kWhite);
    if (showsErrorLine(item)) {
        drawText(renderer, row.x + 10, row.y + 22, fitText(item.error, row.w - 20), kFailureColor);
    }
}

} // namespace

void drawQueueView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    const int selected = clampSelection(snap.selectedQueueIndex, snap.queueCount);

    chrome.header = "QUEUE  Items: " + std::to_string(snap.queueCount) + "  Total: " + humanSize(snap.queueTotalBytes);
    if (snap.failedHistoryCount > 0) {
        chrome.header += "  Failed: " + std::to_string(snap.failedHistoryCount);
    }
    chrome.controls = queueControls(snap);

    const size_t rows = snap.queueVisible.size();
    const int panelHeight = std::clamp(static_cast<int>(rows) * kRowHeight + 60, kMinPanelHeight, kMaxPanelHeight);
    fillRect(renderer, SDL_Rect{48, kListTop, 1040, panelHeight}, SDL_Color{90, 60, 150, 180});
    drawText(renderer, 64, 70, "Total size: " + humanSize(snap.queueTotalBytes), kWhite);
    if (snap.queueCount == 0) {
        drawEmptyQueueMessage(frame);
    }
    for (size_t i = 0; i < rows; ++i) {
        const SDL_Rect row{64, kListTop + 24 + static_cast<int>(i) * kRowHeight, 1008, 22};
        drawQueueRow(renderer, snap.queueVisible[i], row, static_cast<int>(snap.queueStart + i) == selected);
    }
}

} // namespace romm::ui
