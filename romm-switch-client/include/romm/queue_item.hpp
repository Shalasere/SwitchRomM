#pragma once

// One entry of the download queue or its history.

#include "romm/models.hpp"
#include "romm/planner.hpp"

#include <cstdint>
#include <string>

namespace romm {

enum class QueueState { Pending, Downloading, Finalizing, Completed, Resumable, Failed, Cancelled };

struct QueueItem {
    Game game;
    DownloadBundle bundle;
    QueueState state{QueueState::Pending};
    std::string error;

    QueueItem() = default;

    QueueItem(const Game& g, QueueState s, const std::string& errStr = std::string())
        : game(g), state(s), error(errStr) {}
};

// The bytes an item is expected to download: its bundle's files, or the game's size when the
// file list is not known yet.
inline uint64_t plannedBytes(const QueueItem& item) {
    const uint64_t bundleBytes = item.bundle.totalSize();
    return bundleBytes > 0 ? bundleBytes : item.game.sizeBytes;
}

} // namespace romm
