#pragma once

// Files on the SD card for downloads, shared by the download worker: temp part files and their
// manifest, free-space checks, and moving a finished download into place. No network code; the
// only Switch-specific call (setting the archive bit) is behind __SWITCH__, so the host tests
// compile and exercise this file directly.

#include "romm/config.hpp"
#include "romm/manifest.hpp"
#include "romm/models.hpp"
#include "romm/planner.hpp"
#include "romm/queue_item.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace romm {

// Largest part DBI/Tinfoil accept in a FAT32 split folder.
constexpr uint64_t kDbiPartSizeBytes = 0xFFFF0000ULL;

// Part size for a file: DBI-sized parts on FAT32-safe setups, otherwise the whole file in one.
uint64_t partSizeFor(const Config& cfg, uint64_t totalSize);

// Best effort: true if `path` has room for `neededBytes` plus a safety margin, or if free space
// cannot be determined. `outFreeBytes` receives the free space when known.
bool ensureFreeSpace(const std::string& path, uint64_t neededBytes, uint64_t* outFreeBytes = nullptr);

// Delete a directory tree (best effort, logged).
void removeDirRecursive(const std::string& path);
// Remove empty directories from `dir` upwards, stopping at `stopDir`.
void removeEmptyParents(std::filesystem::path dir, const std::filesystem::path& stopDir);

// Size of a finished output: a regular file, or a FAT32 split folder of two-digit parts (00, 01, ...).
// Returns 0 when missing or unreadable.
uint64_t outputSizeOnDisk(const std::filesystem::path& path);

// Make a server-supplied relative path safe to write: drop "." and "..", empty segments,
// control characters and ':', and cap each segment at 80 characters.
std::string sanitizeRelativePath(const std::string& rel);

// Temp parts are named "00.part", "01.part", ... inside the file's temp folder.
std::string partFilePath(const std::string& tmpDir, int index);
// The index and size of every "<n>.part" file in `tmpDir`.
std::vector<std::pair<int, uint64_t>> scanPartFiles(const std::string& tmpDir);
// Total bytes in all *.part files in `tmpDir`.
uint64_t partBytesOnDisk(const std::string& tmpDir);

Manifest buildManifestFor(const Game& g, uint64_t totalSize, uint64_t partSize);
bool writeManifestFile(const std::string& path, const Manifest& m);
bool readManifestFile(const std::string& path, Manifest& m);

// Move a completed temp folder to `finalDir`: one part becomes a plain file, several become a
// split folder (00, 01, ...) with the archive bit set so DBI treats it as one title.
bool finalizeParts(const std::string& tmpDir, const std::string& finalDir);

// A one-file bundle for a queue item that has no file list.
DownloadBundle singleFileBundle(const Game& g);

// Scan the temp folder's manifests and add an entry to `history` for each interrupted, finished or
// failed download not already in `queue` or `history`.
bool loadLocalManifests(const Config& cfg, const std::vector<QueueItem>& queue, std::vector<QueueItem>& history,
                        std::string& outError);

} // namespace romm
