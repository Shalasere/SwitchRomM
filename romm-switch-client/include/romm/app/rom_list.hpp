#pragma once

#include "romm/status.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// The ROM list as shown: the current platform's ROMs (or server search results) narrowed by the
// search text and filter, then sorted. The result is Status::roms.
namespace romm {

struct App;

// Search titles and on-disk completion, cached per source list so typing a search or changing
// the filter does not redo them for every ROM.
struct RomListIndex {
    std::vector<std::string> normalizedTitles;
    uint64_t titlesRevision{0};
    bool titlesFromRemote{false};
    std::unordered_map<std::string, bool> completedById;
    uint64_t completionRevision{0};
    bool completionFromRemote{false};
};

// Left/Right on ROMS: step to the next filter or sort order.
void cycleRomFilter(App& app);
void cycleRomSort(App& app);

// Filters other than All depend on download state, so queue changes require a rebuild.
inline bool romFilterNeedsQueueState(RomFilter filter) {
    return filter != RomFilter::All;
}

// Rebuild status.roms (the filtered, sorted list on screen) from its source list.
// Caller must hold status.mutex.
void rebuildVisibleRomsLocked(App& app, bool resetSelection);
// Rebuild the visible list if its source, options or (for state filters) the queue changed.
void refreshVisibleRomsIfStale(App& app);

} // namespace romm
