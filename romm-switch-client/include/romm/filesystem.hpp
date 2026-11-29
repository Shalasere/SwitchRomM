#pragma once

#include <string>
#include <cstdint>
#include "romm/models.hpp"
#include "romm/config.hpp"

namespace romm {

// Ensure a directory exists, creating it if necessary.
bool ensureDirectory(const std::string& path);
// Check if a file exists.
bool fileExists(const std::string& path);
// Best-effort free-space query for a path (bytes).
uint64_t getFreeSpace(const std::string& path);

// Filesystem-safe path component: printable ASCII without separators; never empty.
// This is the single naming rule for download folders, so lookups match what was written.
std::string safePathComponent(const std::string& in);
// Final output folder name for a ROM: "<Title>_<romId>".
std::string romFolderName(const Game& g);
// <downloadDir>/<platform>/<Title>_<romId>
std::string romFinalDir(const Config& cfg, const Game& g);
// <downloadDir>/temp/<platform>/<romId>: per-ROM scratch area for in-progress downloads.
std::string romTempDir(const Config& cfg, const Game& g);

// Record that a (possibly multi-file) download for this ROM has started or fully finished.
// While the marker exists the ROM is never reported complete, even if some files are on disk.
void markDownloadInProgress(const Config& cfg, const Game& g);
void clearDownloadInProgress(const Config& cfg, const Game& g);

// True when a ROM's final output is on disk and no download for it is in progress.
bool isGameCompletedOnDisk(const Game& g, const Config& cfg);

} // namespace romm
