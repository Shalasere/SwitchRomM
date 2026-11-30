#pragma once

// Save sync (experimental): RetroArch battery saves (.srm/.sav) for ROMs this app downloaded,
// kept in step with RomM's saves. This header is the pure part: which save belongs to a ROM, what
// to do given both sides and the last sync, RetroArch's save folder, and the record of past syncs.
// Files are in save_files.hpp, RomM's endpoints in save_api.hpp.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace romm {

// The console's save file.
struct LocalSave {
    std::string path;
    std::string md5;
    uint64_t sizeBytes{0};
    int64_t modifiedAt{0}; // seconds since 1970 (UTC); only used by the "newest" conflict rule
};

// A save RomM holds for the ROM (its newest one).
struct ServerSave {
    std::string id;
    std::string fileName;
    std::string md5; // RomM's content_hash
    uint64_t sizeBytes{0};
    std::string updatedAt; // as RomM sends it, ISO 8601 UTC
};

// What both sides looked like after the last sync of a ROM.
struct SyncRecord {
    std::string localMd5;
    std::string serverMd5;
    std::string serverId;
};

enum class SyncAction {
    Nothing,  // no save on either side
    InSync,   // both sides already match
    Upload,   // send the console's save to RomM
    Download, // replace the console's save with RomM's
    Conflict, // both changed since the last sync (or never synced and they differ)
};

// Compare both sides with the last sync. Never chooses between two changed saves by itself.
SyncAction decideSync(const std::optional<LocalSave>& local, const std::optional<ServerSave>& server,
                      const std::optional<SyncRecord>& record);

enum class ConflictPolicy { Ask, Newest, Server, Console };

// "Keep the newer" decides only when the two times are this far apart: console clocks and file
// times are not reliable enough for closer calls.
constexpr int64_t kNewestMarginSeconds = 10 * 60;

ConflictPolicy conflictPolicyFromString(const std::string& value);
const char* conflictPolicyName(ConflictPolicy policy); // "ask", "newest", "server", "console"

// How a conflict resolves under `policy`: Upload, Download, or Conflict when the user must choose
// (policy Ask, or Newest when the times cannot be compared or are within kNewestMarginSeconds).
SyncAction resolveConflict(ConflictPolicy policy, const LocalSave& local, const ServerSave& server);

// Seconds since 1970 for an ISO 8601 time such as 2026-11-29T20:05:24.123+00:00; nullopt if unreadable.
std::optional<int64_t> parseIsoTime(const std::string& text);

// The name RetroArch gives a game's save: the stem of the file it loads. For a downloaded ROM that
// is the .m3u playlist if there is one, else the .cue (or .gdi) sheet, else the only file, else the
// largest. Several .cue sheets without a playlist are ambiguous: empty. `files` are paths relative to
// the ROM's folder, with sizes.
std::string saveStemFor(const std::vector<std::pair<std::string, uint64_t>>& files);

// RetroArch's settings that decide where saves go, read from retroarch.cfg's text.
struct RetroArchSaveLayout {
    std::string saveDir{"sdmc:/retroarch/cores/savefiles"};
    bool sortedByCore{true}; // saves sit in a subfolder (named after the core, or the content's folder)
};

RetroArchSaveLayout readRetroArchSaveLayout(const std::string& cfgText);

constexpr const char* kSaveExtensions[] = {".srm", ".sav"};

// Saves synced so far, by RomM ROM id, for one server (ROM ids are only unique per server). Kept in
// save_sync.json beside config.json.
struct SyncState {
    std::string serverUrl;
    std::map<std::string, SyncRecord> byRomId;
};

// A missing file is an empty state. If only the ".tmp" of an interrupted save is left, it is read.
// False when the file exists but cannot be read (the caller must not overwrite it).
bool loadSyncState(const std::string& path, SyncState& out, std::string& err);
bool saveSyncState(const std::string& path, const SyncState& state, std::string& err);

} // namespace romm
