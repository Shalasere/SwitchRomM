#pragma once

// Downloading one queue item's files to the SD card: preflight, resume from temp parts, stream
// with retries, and move each finished file into place. Progress goes to a DownloadReporter, so
// nothing here knows about the UI or the queue.

#include "romm/config.hpp"
#include "romm/download_transfer.hpp"
#include "romm/planner.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace romm {

// Where a bundle download reports its progress. The DownloadManager implements it.
class DownloadReporter : public TransferSink {
public:
    // File `index` of `count` starts; `plannedSize` is RomM's size for it. Every earlier file of
    // the bundle has finished.
    virtual void beginFile(size_t index, size_t count, uint64_t plannedSize) = 0;
    // The current file's real size (from the server), replacing the planned size in the totals.
    virtual void setFileSize(uint64_t bytes) = 0;
    // Bytes of the current file now on the SD card, after resuming, retrying or starting over.
    virtual void setFileDone(uint64_t bytes) = 0;
    // The connection dropped and the download is waiting for Wi-Fi.
    virtual void setWaitingForNetwork(bool waiting) = 0;
};

// Download every file of `bundle` into its ROM folder. On failure returns false with `error`
// saying why; when `stop` was set the caller should treat the item as interrupted.
bool downloadBundle(const DownloadBundle& bundle, DownloadReporter& reporter, const Config& cfg,
                    std::atomic<bool>& stop, std::string& error);

} // namespace romm
