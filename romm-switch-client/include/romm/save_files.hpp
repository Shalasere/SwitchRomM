#pragma once

// Save files on the SD card: finding a ROM's RetroArch save, hashing it, and replacing it from a
// download only after a backup copy exists.

#include "romm/save_sync.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace romm {

// Lower-case hex MD5, as RomM's content_hash.
std::string md5Hex(const std::string& bytes);

// Every file under a downloaded ROM's folder, as (path relative to the folder, size).
std::vector<std::pair<std::string, uint64_t>> romFilesIn(const std::string& romFolder);

// Saves named `<stem>.srm` or `<stem>.sav` (ignoring case) in the save folder or one folder below
// it (RetroArch's per-core folders).
std::vector<std::string> findSaveFiles(const std::string& saveDir, const std::string& stem);

// Saves set aside by a replacement that was interrupted ("<stem>.srm.romm-old" and so on), in the same
// folders findSaveFiles searches.
std::vector<std::string> findInterruptedSaves(const std::string& saveDir, const std::string& stem);

// The suffix writeSaveSafely gives the old save while it swaps the new one in.
constexpr const char* kSetAsideSuffix = ".romm-old";

// The save's size, time and MD5; nullopt if it cannot be read.
std::optional<LocalSave> readLocalSave(const std::string& path);

// Replace (or create) `path` with `bytes`. An existing file is first copied into `backupDir` as
// "<name> <UTC time><ext>"; if that copy fails nothing is written. The old file stays in place
// until the new one is complete. Refuses to run while a set-aside copy from an interrupted earlier
// replacement is still there.
bool writeSaveSafely(const std::string& path, const std::string& bytes, const std::string& backupDir, std::string& err);

} // namespace romm
