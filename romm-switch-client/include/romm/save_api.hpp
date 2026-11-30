#pragma once

// RomM's save endpoints (RomM 5.4): list a ROM's saves, upload one, download one. They need the
// assets.read and assets.write permissions; a token paired without them gets HTTP 403.

#include "romm/config.hpp"
#include "romm/save_sync.hpp"

#include <optional>
#include <string>
#include <vector>

namespace romm {

// How a save request ended, beyond plain success.
enum class SaveApiStatus {
    Ok,
    NotPermitted, // 403: the pairing lacks the save permissions
    Conflict,     // 409: RomM holds a newer save than this device last synced
    Failed,
};

struct SaveApiResult {
    SaveApiStatus status{SaveApiStatus::Failed};
    std::string error;
};

// The newest RetroArch save RomM holds for the ROM (nullopt in `out` when it has none). Saves from
// other emulators, and saves RomM can no longer find on disk, are left out: their files may not be
// RetroArch's format.
SaveApiResult fetchNewestSave(const Config& cfg, const std::string& romId, std::optional<ServerSave>& out);

// Upload `bytes` as the ROM's save, named `fileName`. Kept in RomM's "autosave" slot, which holds the
// last `keepVersions` uploads. `overwrite` replaces RomM's newer save instead of answering 409 (used
// when the user, or the conflict rule, chose the console's save).
SaveApiResult uploadSave(const Config& cfg, const std::string& romId, const std::string& fileName,
                         const std::string& bytes, int keepVersions, bool overwrite, ServerSave& out);

// The ROM's name on this server, to check a ROM folder belongs to it before syncing its save.
SaveApiResult fetchRomName(const Config& cfg, const std::string& romId, std::string& outName);

// The save's bytes.
SaveApiResult downloadSave(const Config& cfg, const ServerSave& save, std::string& outBytes);

// Parse RomM's list of saves and pick the newest by updated_at. Exposed for the tests.
bool newestSaveFromJson(const std::string& body, std::optional<ServerSave>& out, std::string& err);

} // namespace romm
