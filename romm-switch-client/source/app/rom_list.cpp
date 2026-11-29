#include "romm/app/rom_list.hpp"

#include "romm/app/app.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/text.hpp"

#include <algorithm>
#include <optional>
#include <unordered_map>

namespace romm {

namespace {

// Which list feeds the visible ROMs: remote search results while they match the current
// platform and query, otherwise the platform's full list.
bool usesRemoteSearchLocked(const App& app) {
    const RemoteSearch& search = app.browser.remoteSearch;
    return search.active && app.status.currentPlatformId == search.platformId &&
           app.status.romSearchQuery == search.query;
}

std::unordered_map<std::string, QueueState> queueStateByIdLocked(const Status& status) {
    std::unordered_map<std::string, QueueState> stateById;
    stateById.reserve(status.downloadQueue.size() + status.downloadHistory.size());
    for (const auto& item : status.downloadHistory) {
        if (!item.game.id.empty()) {
            stateById[item.game.id] = item.state;
        }
    }
    for (const auto& item : status.downloadQueue) {
        if (!item.game.id.empty()) {
            stateById[item.game.id] = item.state;
        }
    }
    return stateById;
}

} // namespace

void cycleRomFilter(App& app) {
    Status& status = app.status;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.currentView != Status::View::ROMS) {
            return;
        }
        switch (status.romFilter) {
            case RomFilter::All:
                status.romFilter = RomFilter::Queued;
                break;
            case RomFilter::Queued:
                status.romFilter = RomFilter::Resumable;
                break;
            case RomFilter::Resumable:
                status.romFilter = RomFilter::Failed;
                break;
            case RomFilter::Failed:
                status.romFilter = RomFilter::Completed;
                break;
            case RomFilter::Completed:
                status.romFilter = RomFilter::NotQueued;
                break;
            case RomFilter::NotQueued:
                status.romFilter = RomFilter::All;
                break;
        }
        status.romListOptionsRevision++;
    }
    logLine(std::string("ROM filter -> ") + romFilterLabel(status.romFilter));
}

void cycleRomSort(App& app) {
    Status& status = app.status;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.currentView != Status::View::ROMS) {
            return;
        }
        switch (status.romSort) {
            case RomSort::TitleAsc:
                status.romSort = RomSort::TitleDesc;
                break;
            case RomSort::TitleDesc:
                status.romSort = RomSort::SizeDesc;
                break;
            case RomSort::SizeDesc:
                status.romSort = RomSort::SizeAsc;
                break;
            case RomSort::SizeAsc:
                status.romSort = RomSort::TitleAsc;
                break;
        }
        status.romListOptionsRevision++;
    }
    logLine(std::string("ROM sort -> ") + romSortLabel(status.romSort));
}

void rebuildVisibleRomsLocked(App& app, bool resetSelection) {
    Status& status = app.status;
    RomListIndex& index = app.browser.index;
    const bool fromRemote = usesRemoteSearchLocked(app);
    const auto& source = fromRemote ? app.browser.remoteSearch.games : status.romsAll;
    const uint64_t sourceRevision = fromRemote ? app.browser.remoteSearch.revision : status.romsAllRevision;

    if (index.titlesRevision != sourceRevision || index.titlesFromRemote != fromRemote ||
        index.normalizedTitles.size() != source.size()) {
        index.normalizedTitles.clear();
        index.normalizedTitles.reserve(source.size());
        for (const auto& g : source) {
            index.normalizedTitles.push_back(normalizeSearchText(g.title));
        }
        index.titlesRevision = sourceRevision;
        index.titlesFromRemote = fromRemote;
    }
    if (index.completionRevision != sourceRevision || index.completionFromRemote != fromRemote) {
        index.completedById.clear();
        index.completionRevision = sourceRevision;
        index.completionFromRemote = fromRemote;
    }

    const auto stateById = queueStateByIdLocked(status);
    auto isCompleted = [&](const Game& g) {
        if (g.id.empty()) {
            return false;
        }
        auto it = index.completedById.find(g.id);
        if (it != index.completedById.end()) {
            return it->second;
        }
        const bool completed = isGameCompletedOnDisk(g, app.config);
        index.completedById[g.id] = completed;
        return completed;
    };
    auto matchesFilter = [&](const Game& g) {
        std::optional<QueueState> state;
        if (!g.id.empty()) {
            if (auto it = stateById.find(g.id); it != stateById.end()) {
                state = it->second;
            }
        }
        switch (status.romFilter) {
            case RomFilter::All:
                return true;
            case RomFilter::Queued:
                return state && (*state == QueueState::Pending || *state == QueueState::Downloading ||
                                 *state == QueueState::Finalizing);
            case RomFilter::Resumable:
                return state && *state == QueueState::Resumable;
            case RomFilter::Failed:
                return state && *state == QueueState::Failed;
            case RomFilter::Completed:
                return (state && *state == QueueState::Completed) || isCompleted(g);
            case RomFilter::NotQueued:
                return !state && !isCompleted(g);
        }
        return true;
    };

    const std::string search = normalizeSearchText(status.romSearchQuery);
    std::vector<size_t> shown;
    shown.reserve(source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        if (!search.empty() &&
            (i >= index.normalizedTitles.size() || index.normalizedTitles[i].find(search) == std::string::npos)) {
            continue;
        }
        if (matchesFilter(source[i])) {
            shown.push_back(i);
        }
    }

    auto titleOf = [&](size_t i) -> const std::string& {
        return i < index.normalizedTitles.size() ? index.normalizedTitles[i] : source[i].title;
    };
    auto titleBefore = [&](size_t a, size_t b) {
        if (titleOf(a) != titleOf(b)) {
            return titleOf(a) < titleOf(b);
        }
        return source[a].id < source[b].id;
    };
    switch (status.romSort) {
        case RomSort::TitleAsc:
            std::sort(shown.begin(), shown.end(), titleBefore);
            break;
        case RomSort::TitleDesc:
            std::sort(shown.begin(), shown.end(), [&](size_t a, size_t b) { return titleBefore(b, a); });
            break;
        case RomSort::SizeDesc:
            std::sort(shown.begin(), shown.end(), [&](size_t a, size_t b) {
                if (source[a].sizeBytes != source[b].sizeBytes) {
                    return source[a].sizeBytes > source[b].sizeBytes;
                }
                return titleBefore(a, b);
            });
            break;
        case RomSort::SizeAsc:
            std::sort(shown.begin(), shown.end(), [&](size_t a, size_t b) {
                if (source[a].sizeBytes != source[b].sizeBytes) {
                    return source[a].sizeBytes < source[b].sizeBytes;
                }
                return titleBefore(a, b);
            });
            break;
    }

    std::vector<Game> visible;
    visible.reserve(shown.size());
    for (size_t i : shown) {
        visible.push_back(source[i]);
    }
    status.roms = std::move(visible);
    status.romsRevision++;

    if (resetSelection) {
        status.selectedRomIndex = 0;
    } else if (status.selectedRomIndex >= static_cast<int>(status.roms.size())) {
        status.selectedRomIndex = status.roms.empty() ? 0 : static_cast<int>(status.roms.size()) - 1;
    } else if (status.selectedRomIndex < 0) {
        status.selectedRomIndex = 0;
    }
}

void refreshVisibleRomsIfStale(App& app) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    std::lock_guard<std::mutex> lock(status.mutex);
    const bool sourceChanged = status.romsAllRevision != browser.builtRomsAllRevision ||
                               status.romListOptionsRevision != browser.builtOptionsRevision;
    const bool queueChanged = status.downloadQueueRevision != browser.builtQueueRevision ||
                              status.downloadHistoryRevision != browser.builtHistoryRevision;
    if (sourceChanged || (romFilterNeedsQueueState(status.romFilter) && queueChanged)) {
        rebuildVisibleRomsLocked(app, false);
    }
    browser.builtRomsAllRevision = status.romsAllRevision;
    browser.builtOptionsRevision = status.romListOptionsRevision;
    browser.builtQueueRevision = status.downloadQueueRevision;
    browser.builtHistoryRevision = status.downloadHistoryRevision;
}

} // namespace romm
