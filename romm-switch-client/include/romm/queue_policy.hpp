#pragma once

#include "romm/queue_item.hpp"

#include <vector>

namespace romm {

// Whether a game can be added to the queue: not while it is already queued, or after it finished
// downloading this session. A failed attempt may be queued again.
inline bool canEnqueueGame(const std::vector<QueueItem>& queue, const std::vector<QueueItem>& history,
                           const Game& game) {
    for (const auto& qi : queue) {
        if (qi.game.id == game.id) {
            return false;
        }
    }
    for (const auto& qi : history) {
        if (qi.game.id == game.id && qi.state == QueueState::Completed) {
            return false;
        }
    }
    return true;
}

} // namespace romm
