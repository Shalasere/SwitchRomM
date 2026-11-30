#include "romm/app/download_queue.hpp"

#include "romm/api.hpp"
#include "romm/app/app.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/logger.hpp"
#include "romm/network.hpp"
#include "romm/planner.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <optional>
#include <utility>

namespace romm {

namespace {

constexpr int kTraceFramesAfterNavigation = 8;
constexpr int kTraceFramesAfterDuplicate = 4;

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
    DownloadBundle bundle;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        bundle = buildBundleFromGame(enriched, status.platformPrefs);
    }
    if (!bundle.files.empty()) {
        enriched.sizeBytes = bundle.totalSize();
    }
    QueueItem item;
    item.game = enriched;
    item.bundle = bundle;
    if (!app.downloads.enqueue(std::move(item))) {
        logLine("ROM already queued this session: " + enriched.title);
        app.render.traceNextFrames(kTraceFramesAfterDuplicate);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        replaceListedGameLocked(status, enriched);
        if (romFilterNeedsQueueState(status.romFilter)) {
            rebuildVisibleRomsLocked(app, false);
        } else {
            status.romsRevision++;
        }
        status.selectedQueueIndex = 0;
        status.queueReorderActive = false;
        status.prevQueueView = Status::View::DETAIL;
        status.currentView = Status::View::QUEUE;
    }
    app.downloads.persist();
    logLine("Queued ROM: " + enriched.title + " | Queue size=" + std::to_string(app.downloads.queueSize()));
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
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
        setNetBusyLocked(status, "Fetching file list...", SDL_GetTicks());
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
        clearNetBusyLocked(status);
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
                " items=" + std::to_string(app.downloads.queueSize()));
    }
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
}

void moveQueueCursorLocked(App& app, int delta) {
    Status& status = app.status;
    DownloadManager& downloads = app.downloads;
    const int size = static_cast<int>(downloads.queueSize());
    if (!status.queueReorderActive) {
        status.selectedQueueIndex = std::max(0, std::min(size - 1, status.selectedQueueIndex + delta));
        return;
    }
    // Reordering swaps the picked-up item with its neighbour, but only among pending items, so the
    // worker never sees the item it is downloading move. The item is found by id: finished
    // downloads leave the front of the queue and shift every position.
    const int firstPending = static_cast<int>(downloads.firstPendingIndex());
    const std::optional<size_t> picked = downloads.indexOf(status.queuePickedId);
    if (firstPending >= size || !picked) {
        return;
    }
    const int from = static_cast<int>(*picked);
    status.selectedQueueIndex = from;
    const int to = from + delta;
    if (to < firstPending || to >= size) {
        return;
    }
    if (downloads.swapPending(static_cast<size_t>(from), static_cast<size_t>(to))) {
        status.selectedQueueIndex = to;
    }
}

void toggleQueueReorder(App& app) {
    Status& status = app.status;
    DownloadManager& downloads = app.downloads;
    if (downloads.queueEmpty()) {
        return;
    }
    bool toggled = false;
    bool pickedUp = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.queueReorderActive) {
            status.queueReorderActive = false;
            toggled = true;
        } else {
            const size_t firstPending = downloads.firstPendingIndex();
            if (firstPending >= downloads.queueSize()) {
                logLine("Queue reorder: no pending items to move.");
            } else {
                status.selectedQueueIndex = std::max(status.selectedQueueIndex, static_cast<int>(firstPending));
                if (downloads.isPending(static_cast<size_t>(status.selectedQueueIndex))) {
                    status.queuePickedId = downloads.idAt(static_cast<size_t>(status.selectedQueueIndex));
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
        downloads.persist();
    }
    logLine(std::string("Queue reorder ") + (pickedUp ? "enabled" : "disabled") +
            " idx=" + std::to_string(status.selectedQueueIndex));
}

bool removePickedUpQueueItem(App& app) {
    Status& status = app.status;
    DownloadManager& downloads = app.downloads;
    std::string removedTitle;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.currentView != Status::View::QUEUE || !status.queueReorderActive) {
            return false;
        }
        const std::optional<size_t> idx = downloads.indexOf(status.queuePickedId);
        if (!idx || !downloads.removePending(*idx, &removedTitle)) {
            logLine("Queue delete ignored (only pending items can be removed).");
            return false;
        }
        status.queueReorderActive = false;
        const int size = static_cast<int>(downloads.queueSize());
        if (status.selectedQueueIndex >= size) {
            status.selectedQueueIndex = size == 0 ? 0 : size - 1;
        }
    }
    downloads.persist();
    logLine("Removed from queue: " + removedTitle);
    return true;
}

void startQueuedDownloads(App& app) {
    Status& status = app.status;
    bool inQueue = false;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        inQueue = status.currentView == Status::View::QUEUE;
    }
    if (!inQueue || app.downloads.queueEmpty()) {
        logLine("StartDownload ignored: not in the queue view or the queue is empty.");
        return;
    }
    if (app.downloads.running()) {
        logLine("Download already running; opening DOWNLOADING view.");
    } else if (!app.downloads.start(app.config)) {
        logLine("Downloads could not start.");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.currentView = Status::View::DOWNLOADING;
        status.burnInMode = false;
    }
    app.render.traceNextFrames(kTraceFramesAfterNavigation);
    app.viewChangedThisFrame = true;
}

} // namespace romm
