#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/job_manager.hpp"
#include "romm/models.hpp"
#include "romm/status.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Browsing the library: the platform list, each platform's ROM list (fetched page by page in the
// background and cached), and the ROM list's search, filter and sort.
namespace romm {

struct App;

// A platform's ROM list is reused for this long before the server is asked whether it changed.
constexpr uint32_t kPlatformRomsCacheTtlMs = 2 * 60 * 1000;
// ROM lists kept for platforms other than the current one.
constexpr size_t kPlatformRomsCacheMaxEntries = 2;
// A small first page gets the list on screen quickly; the rest arrives in larger pages.
constexpr size_t kRomsFirstPageLimit = 250;
constexpr size_t kRomsNextPageLimit = 500;
// Platforms with at least this many ROMs are searched on the server rather than locally.
constexpr size_t kRemoteSearchThreshold = 1200;
constexpr size_t kRemoteSearchLimit = 250;
// Wait this long before sending a search so quick successive edits send only the last one.
constexpr uint32_t kRemoteSearchCoalesceMs = 120;

struct PlatformListRequest {
    Config config;
    uint64_t generation{0};
};

struct PlatformListResult {
    uint64_t generation{0};
    bool ok{false};
    std::vector<Platform> platforms;
    std::string error;
    ErrorInfo info;
};

struct RomFetchRequest {
    // Probe asks only for the list's identifier digest, to learn whether a cached list is still
    // current; Page fetches ROMs.
    enum class Mode { Probe, Page };

    Config config;
    Mode mode{Mode::Page};
    std::string pid;
    std::string slug;
    std::string name;
    std::string cachedIdentifierDigest;
    size_t offset{0};
    size_t limit{kRomsFirstPageLimit};
    uint64_t generation{0};
};

struct RomFetchResult {
    RomFetchRequest req;
    bool ok{false};
    std::vector<Game> games;
    size_t offset{0};
    size_t limit{0};
    bool hasMore{false};
    size_t nextOffset{0};
    size_t total{0};
    bool totalKnown{false};
    bool probeOnly{false};
    bool probeUnchanged{false};
    bool probeFailed{false};
    std::string identifierDigest;
    std::string error;
    ErrorInfo errorInfo{};
};

struct RemoteSearchRequest {
    Config config;
    std::string pid;
    std::string query;
    size_t limit{kRemoteSearchLimit};
    uint64_t generation{0};
};

struct RemoteSearchResult {
    RemoteSearchRequest req;
    bool ok{false};
    std::vector<Game> games;
    std::string error;
    ErrorInfo errorInfo{};
};

// A ROM list kept for a platform the user browsed earlier.
struct CachedPlatformRoms {
    std::vector<Game> games;
    std::string slug;
    std::string name;
    std::string identifierDigest;
    uint32_t fetchedAtMs{0};
};

// Results of a server-side search. While active (and still matching the current platform and
// query) they replace the local ROM list as the source for the visible list.
struct RemoteSearch {
    std::vector<Game> games;
    bool active{false};
    std::string query;
    std::string platformId;
    uint64_t revision{0};
    uint64_t generation{0};
    bool inFlight{false};

    void clear() {
        active = false;
        games.clear();
        query.clear();
        platformId.clear();
        revision++;
    }
};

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

struct RomBrowser {
    LatestJobWorker<PlatformListRequest, PlatformListResult> platformJobs;
    uint64_t platformGeneration{0};

    LatestJobWorker<RomFetchRequest, RomFetchResult> romFetchJobs;
    std::unordered_map<std::string, CachedPlatformRoms> otherPlatforms;
    uint32_t currentFetchedAtMs{0};
    std::string currentIdentifierDigest;
    size_t nextPageOffset{0};
    size_t nextPageLimit{kRomsNextPageLimit};

    LatestJobWorker<RemoteSearchRequest, RemoteSearchResult> remoteSearchJobs;
    RemoteSearch remoteSearch;

    RomListIndex index;
    // Revisions the visible list was last built from.
    uint64_t builtRomsAllRevision{0};
    uint64_t builtOptionsRevision{0};
    uint64_t builtQueueRevision{0};
    uint64_t builtHistoryRevision{0};
};

void startRomBrowserWorkers(RomBrowser& browser);
void stopRomBrowserWorkers(RomBrowser& browser);

// Platform list.
void requestPlatformList(App& app);
void pollPlatformList(App& app);

// Open the highlighted platform: from cache when fresh, otherwise probe or fetch in the background.
void openSelectedPlatform(App& app);
void pollRomFetch(App& app);
void pollRemoteSearch(App& app);

// B on PLATFORMS while a ROM list is loading: drop the request and stay put.
// Caller holds status.mutex.
void cancelRomFetchLocked(App& app);
// Leaving for the ACCOUNT view: ignore every result still in flight.
void abandonLibraryRequests(App& app);
// Drop all loaded and cached ROM lists (after a server or account change).
void forgetLoadedRoms(App& app);

// ROM list options.
void cycleRomFilter(App& app);
void cycleRomSort(App& app);
void editRomSearch(App& app);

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
