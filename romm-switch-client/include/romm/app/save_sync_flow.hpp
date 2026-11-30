#pragma once

#include "romm/input.hpp"
#include "romm/latest_job_worker.hpp"
#include "romm/save_sync_job.hpp"

#include <cstdint>

// Save sync from the UI (experimental, off unless turned on in Settings): X on a downloaded ROM's
// detail page syncs that game's save; "Sync all saves" in Settings syncs every downloaded game. The
// work runs in the background; the SAVE_SYNC screen shows the outcome and settles a conflict when
// the conflict rule is "ask".
namespace romm {

struct App;

struct SaveSyncWorker {
    LatestJobWorker<SaveSyncRequest, SaveSyncResult> jobs;
    uint64_t generation{0};
};

void startSaveSyncWorker(SaveSyncWorker& worker);
void syncSelectedRomSave(App& app);
void syncAllSaves(App& app);
void pollSaveSync(App& app);
bool onSaveSyncAction(App& app, Action action);

} // namespace romm
