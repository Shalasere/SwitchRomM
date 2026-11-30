#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/job_manager.hpp"
#include "romm/models.hpp"
#include "romm/status.hpp"

#include <cstdint>
#include <string>

// The download queue as the UI drives it: adding a ROM (after fetching its file list), moving
// and removing queued items, and starting downloads. The queue itself is the DownloadManager's.
namespace romm {

struct App;

// A ROM's file list is fetched only when it is queued; it can take seconds, so it runs off the
// UI thread.
struct EnrichRequest {
    Config config;
    Game game;
    uint64_t generation{0};
};

struct EnrichResult {
    uint64_t generation{0};
    bool ok{false};
    Game game;
    std::string error;
    ErrorInfo info;
};

struct QueueEnrichment {
    LatestJobWorker<EnrichRequest, EnrichResult> jobs;
    uint64_t generation{0};
    bool inFlight{false};
};

void startEnrichWorker(QueueEnrichment& enrichment);

// A on DETAIL: fetch the selected ROM's files, then queue it (see pollEnrichedRom).
void queueSelectedRom(App& app);
void pollEnrichedRom(App& app);

// Y from any view: show the queue, remembering where to go back to.
void openQueue(App& app);
// D-pad on QUEUE: move the cursor, or the picked-up item while reordering.
// Caller holds status.mutex.
void moveQueueCursorLocked(App& app, int delta);
// A on QUEUE: pick up the selected pending item to reorder it, or drop it.
void toggleQueueReorder(App& app);
// Minus on QUEUE while reordering: remove the picked-up item. Returns true if it was removed.
bool removePickedUpQueueItem(App& app);
// X on QUEUE: start downloading, or show the progress screen if already running.
void startQueuedDownloads(App& app);

} // namespace romm
