#pragma once

#include "romm/paths.hpp"
#include "romm/config.hpp"
#include "romm/queue_item.hpp"
#include <string>
#include <vector>

namespace romm {

// Persisted queue snapshot path (on SD).

// Save the queue's pending and resumable entries to disk (removing the file when there are none).
// Safe to call from several threads; writes happen one at a time.
bool saveQueueState(const std::vector<QueueItem>& queue, std::string& outError,
                    const std::string& path = kQueueStatePath);

// Append the saved entries to `queue`, skipping ROMs already queued, finished on disk, or
// completed or cancelled in `history`.
bool loadQueueState(const Config& cfg, std::vector<QueueItem>& queue, const std::vector<QueueItem>& history,
                    std::string& outError, const std::string& path = kQueueStatePath);

} // namespace romm
