#include "romm/app/download_queue.hpp"

#include "romm/api.hpp"
#include "romm/app/app.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/downloader.hpp"
#include "romm/logger.hpp"
#include "romm/network.hpp"
#include "romm/planner.hpp"
#include "romm/queue_policy.hpp"
#include "romm/queue_store.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <utility>

namespace romm {

namespace {

constexpr int kTraceFramesAfterNavigation = 8;
constexpr int kTraceFramesAfterDuplicate = 4;

uint64_t queuedBytes(const QueueItem& item) {
    const uint64_t bundleBytes = item.bundle.totalSize();
    return bundleBytes > 0 ? bundleBytes : item.game.sizeBytes;
}

// Items before the first pending one are downloading or finishing, and the worker owns them.
// Returns the queue size when nothing is pending.
int firstPendingIndexLocked(const Status& status) {
    const auto& queue = status.downloadQueue;
    auto it = std::find_if(queue.begin(), queue.end(),
                           [](const QueueItem& item) { return item.state == QueueState::Pending; });
    return static_cast<int>(it - queue.begin());
}

// The enriched game carries its file list; put it everywhere the list shows that ROM.
void replaceListedGameLocked(Status& status, const Game& enriched) {
    for (auto* list : {&status.roms, &status.romsAll}) {
        auto it = std::find_if(list->begin(), list->end(), [&](const Game& g) { return g.id == enriched.id; });
        if (it != list->end()) {
            *it = enriched;
        }
    }
}

void enqueueEnrichedRom(App& app, Game enriched) {
    Status& status = app.status;
    const DownloadBundle bundle = buildBundleFromGame(enriched, status.platformPrefs);
    if (!bundle.files.empty()) {
        enriched.sizeBytes = bundle.totalSize();
    }
    if (!canEnqueueGame(status, enriched)) {
        logLine("ROM already queued this session: " + enriched.title);
        app.render.traceNextFrames(kTraceFramesAfterDuplicate);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        replaceListedGameLocked(status, enriched);
        QueueItem item;
        item.game = enriched;
        item.bundle = bundle;
        item.state = QueueState::Pending;
        status.downloadQueue.push_back(std::move(item));
        status.downloadQueueRevision++;
        if (romFilterNeedsQueueState(status.romFilter)) {
            rebuildVisibleRomsLocked(app, false);
        } else {
            status.romsRevision++;
        }
        status.selectedQueueIndex = 0;
        status.queueReorderActive = false;
        status.downloadCompleted = false; // new work is pending, so drop the "all done" banner
        status.prevQueueView = Status::View::DETAIL;
        status.currentView = Status::View::QUEUE;
    }
    recomputeQueueTotals(status);
    persistQueueState(status);
    logLine("Queued ROM: " + enriched.title + " | Queue size=" + std::to_string(status.downloadQueue.size()));
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
}

// Reset progress counters and mark the first item as downloading before the worker starts, so
// the DOWNLOADING screen has sensible numbers on its first frame.
void prepareProgressForNewRunLocked(Status& status) {
    status.currentView = Status::View::DOWNLOADING;
    status.burnInMode = false;
    status.currentDownloadIndex.store(0);
    status.currentDownloadedBytes.store(0);
    status.totalDownloadedBytes.store(0);
    status.totalDownloadBytes.store(0);
    status.downloadCompleted = false;
    for (const auto& item : status.downloadQueue) {
        status.totalDownloadBytes.fetch_add(queuedBytes(item));
    }
    if (!status.downloadQueue.empty()) {
        QueueItem& first = status.downloadQueue[0];
        status.currentDownloadSize.store(queuedBytes(first));
        status.currentDownloadTitle = first.bundle.title.empty() ? first.game.title : first.bundle.title;
        first.state = QueueState::Downloading;
        status.downloadQueueRevision++;
    }
}

} // namespace

void startEnrichWorker(QueueEnrichment& enrichment) {
    enrichment.jobs.start([](const EnrichRequest& req) {
        EnrichResult result;
        result.generation = req.generation;
        result.game = req.game;
        result.ok = enrichGameWithFiles(req.config, result.game, result.error, &result.info);
        return result;
    });
}

void queueSelectedRom(App& app) {
    QueueEnrichment& enrichment = app.enrichment;
    if (enrichment.inFlight) {
        return; // one at a time; the first press is still fetching
    }
    EnrichRequest req;
    {
        Status& status = app.status;
        std::lock_guard<std::mutex> lock(status.mutex);
        const int sel = status.selectedRomIndex;
        if (sel < 0 || sel >= static_cast<int>(status.roms.size())) {
            return;
        }
        req.game = status.roms[static_cast<size_t>(sel)];
        status.netBusy = true;
        status.netBusyWhat = "Fetching file list...";
        status.netBusySinceMs = SDL_GetTicks();
    }
    req.config = app.session.snapshot();
    req.generation = ++enrichment.generation;
    enrichment.inFlight = true;
    enrichment.jobs.submit(std::move(req));
}

void pollEnrichedRom(App& app) {
    QueueEnrichment& enrichment = app.enrichment;
    auto result = enrichment.jobs.pollResult();
    if (!result || result->generation != enrichment.generation) {
        return;
    }
    Status& status = app.status;
    enrichment.inFlight = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.netBusy = false;
        status.netBusyWhat.clear();
    }
    if (result->ok) {
        enqueueEnrichedRom(app, std::move(result->game));
        return;
    }
    std::lock_guard<std::mutex> lock(status.mutex);
    status.currentView = Status::View::ERROR;
    status.lastError = result->error;
    status.lastErrorInfo =
        result->info.code == ErrorCode::None ? classifyError(result->error, ErrorCategory::Data) : result->info;
    explainIfOffline(status.lastErrorInfo);
    logLine("Failed to enrich ROM with files: " + result->error);
}

void applyWorkerEvents(Status& status) {
    std::lock_guard<std::mutex> lock(status.mutex);
    if (status.workerEvents.empty()) {
        return;
    }
    for (const auto& event : status.workerEvents) {
        if (event.type == WorkerEventType::DownloadFailureState) {
            status.lastDownloadFailed.store(event.failed);
            status.lastDownloadError = event.message;
        } else if (event.type == WorkerEventType::DownloadCompletion) {
            status.downloadCompleted = true;
        }
    }
    status.workerEvents.clear();
}

void openQueue(App& app) {
    Status& status = app.status;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        // Remember the last browsing view so B returns there, not to the progress screen.
        if (status.currentView != Status::View::QUEUE && status.currentView != Status::View::DOWNLOADING) {
            status.prevQueueView = status.currentView;
        }
        status.currentView = Status::View::QUEUE;
        status.selectedQueueIndex = 0;
        status.queueReorderActive = false;
        logLine(std::string("Opened queue view from ") + ui::viewName(status.prevQueueView) +
                " items=" + std::to_string(status.downloadQueue.size()));
    }
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
}

void moveQueueCursorLocked(Status& status, int delta) {
    auto& queue = status.downloadQueue;
    const int size = static_cast<int>(queue.size());
    if (!status.queueReorderActive) {
        status.selectedQueueIndex = std::max(0, std::min(size - 1, status.selectedQueueIndex + delta));
        return;
    }
    // Reordering swaps the picked-up item with its neighbour, but only among pending items,
    // so the worker never sees the item it is downloading move.
    const int firstPending = firstPendingIndexLocked(status);
    if (firstPending >= size) {
        return;
    }
    status.selectedQueueIndex = std::max(status.selectedQueueIndex, firstPending);
    const int from = status.selectedQueueIndex;
    const int to = from + delta;
    if (to < firstPending || to >= size) {
        return;
    }
    if (queue[static_cast<size_t>(from)].state != QueueState::Pending ||
        queue[static_cast<size_t>(to)].state != QueueState::Pending) {
        return;
    }
    std::swap(queue[static_cast<size_t>(from)], queue[static_cast<size_t>(to)]);
    status.selectedQueueIndex = to;
    status.downloadQueueRevision++;
}

void toggleQueueReorder(App& app) {
    Status& status = app.status;
    bool toggled = false;
    bool pickedUp = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.downloadQueue.empty()) {
            return;
        }
        if (status.queueReorderActive) {
            status.queueReorderActive = false;
            toggled = true;
        } else {
            const int firstPending = firstPendingIndexLocked(status);
            if (firstPending >= static_cast<int>(status.downloadQueue.size())) {
                logLine("Queue reorder: no pending items to move.");
            } else {
                status.selectedQueueIndex = std::max(status.selectedQueueIndex, firstPending);
                if (status.downloadQueue[static_cast<size_t>(status.selectedQueueIndex)].state == QueueState::Pending) {
                    status.queueReorderActive = true;
                    toggled = true;
                    pickedUp = true;
                } else {
                    logLine("Queue reorder: selected item is not pending; cannot move.");
                }
            }
        }
    }
    if (!toggled) {
        return;
    }
    // Save once when the item is dropped rather than on every move, to spare the SD card.
    if (!pickedUp) {
        persistQueueState(status);
    }
    logLine(std::string("Queue reorder ") + (pickedUp ? "enabled" : "disabled") +
            " idx=" + std::to_string(status.selectedQueueIndex));
}

bool removePickedUpQueueItem(App& app) {
    Status& status = app.status;
    std::string removedTitle;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.currentView != Status::View::QUEUE || !status.queueReorderActive) {
            return false;
        }
        const int idx = status.selectedQueueIndex;
        if (idx < 0 || idx >= static_cast<int>(status.downloadQueue.size())) {
            return false;
        }
        const QueueItem& item = status.downloadQueue[static_cast<size_t>(idx)];
        if (item.state != QueueState::Pending) {
            logLine("Queue delete ignored (only pending items can be removed).");
            return false;
        }
        removedTitle = item.game.title;
        status.downloadQueue.erase(status.downloadQueue.begin() + idx);
        status.downloadQueueRevision++;
        status.queueReorderActive = false;
        if (status.selectedQueueIndex >= static_cast<int>(status.downloadQueue.size())) {
            status.selectedQueueIndex =
                status.downloadQueue.empty() ? 0 : static_cast<int>(status.downloadQueue.size()) - 1;
        }
    }
    recomputeQueueTotals(status);
    persistQueueState(status);
    logLine("Removed from queue: " + removedTitle);
    return true;
}

void startQueuedDownloads(App& app) {
    Status& status = app.status;
    bool canStart = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        canStart = status.currentView == Status::View::QUEUE && !status.downloadQueue.empty();
    }
    if (!canStart) {
        logLine("StartDownload ignored: not in the queue view or the queue is empty.");
        return;
    }
    if (status.downloadWorkerRunning.load()) {
        logLine("Download already running; opening DOWNLOADING view.");
        std::lock_guard<std::mutex> lock(status.mutex);
        status.currentView = Status::View::DOWNLOADING;
    } else {
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            prepareProgressForNewRunLocked(status);
        }
        logLine("Starting downloads for queue size=" + std::to_string(status.downloadQueue.size()) +
                " totalBytes=" + std::to_string(status.totalDownloadBytes.load()));
        startDownloadWorker(status, app.config);
    }
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
}

void recomputeQueueTotals(Status& status) {
    std::lock_guard<std::mutex> lock(status.mutex);
    uint64_t remaining = 0;
    // Include what is left of the file being downloaded now.
    if (status.downloadWorkerRunning.load()) {
        const uint64_t currentSize = status.currentDownloadSize.load();
        const uint64_t currentDone = status.currentDownloadedBytes.load();
        if (currentSize > currentDone) {
            remaining += currentSize - currentDone;
        }
    }
    for (const auto& item : status.downloadQueue) {
        if (item.state != QueueState::Downloading) { // counted above from its progress
            remaining += item.bundle.totalSize();
        }
    }
    status.totalDownloadBytes.store(status.totalDownloadedBytes.load() + remaining);
}

void persistQueueState(const Status& status) {
    std::string error;
    if (!saveQueueState(status, error)) {
        logLine("Queue state save warning: " + error);
    }
}

} // namespace romm
