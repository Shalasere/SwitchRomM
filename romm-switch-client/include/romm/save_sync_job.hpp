#pragma once

// One save-sync run, on a background worker: for each ROM, find its RetroArch save, compare it with
// RomM's newest save and the last sync, then upload, download (after a backup) or report a
// conflict. The record of past syncs is updated after each ROM.

#include "romm/config.hpp"
#include "romm/paths.hpp"
#include "romm/save_sync.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace romm {

// A ROM this app downloaded.
struct SaveSyncTarget {
    std::string romId;
    std::string title;
    std::string romFolder; // <download_dir>/<platform>/<Title>_<romId>
};

// Every ROM folder under the download folder (the temp folder is skipped).
std::vector<SaveSyncTarget> downloadedRoms(const std::string& downloadDir);

struct SaveSyncRequest {
    Config config;
    std::vector<SaveSyncTarget> roms;
    // Set when the user chose how to settle a conflict: Upload or Download, for the single ROM, with
    // the two saves they were shown. If either has changed since, the conflict is shown again.
    std::optional<SyncAction> forced;
    std::string shownServerId;
    std::string shownLocalMd5;
    uint64_t generation{0};
    // Where the run keeps its record and backups, and reads RetroArch's settings (tests point
    // these elsewhere).
    std::string statePath{kSaveSyncStatePath};
    std::string backupsDir{kSaveBackupsDir};
    std::string retroarchConfigPath{kRetroArchConfigPath};
};

struct SaveSyncOutcome {
    enum class Kind { Uploaded, Downloaded, InSync, NoSave, Conflict, Skipped, Failed } kind{Kind::Failed};
    SaveSyncTarget rom;
    std::string detail; // why, for Skipped and Failed
    std::optional<LocalSave> local;
    std::optional<ServerSave> server; // both set for Conflict
};

struct SaveSyncResult {
    uint64_t generation{0};
    std::vector<SaveSyncOutcome> outcomes;
    bool notPermitted{false}; // RomM refused save access: the pairing needs the save permissions
};

SaveSyncResult runSaveSync(const SaveSyncRequest& request);

// "Uploaded", "Already in sync" and so on, for the result screen.
std::string describeOutcome(const SaveSyncOutcome& outcome);

} // namespace romm
