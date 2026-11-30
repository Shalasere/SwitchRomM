#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/job_manager.hpp"
#include "romm/app/rom_list.hpp"
#include "romm/models.hpp"
#include "romm/status.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Browsing the library: the platform list, and each platform's ROM list, fetched page by page in
// the background, cached, and searched on the server for large platforms.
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
    uint64_t builtDownloadsRevision{0};
};

// The background jobs (source/app/rom_fetch.cpp). They run off the UI thread and touch no App state.
RomFetchResult runRomFetch(const RomFetchRequest& req);
RemoteSearchResult runRemoteSearch(const RemoteSearchRequest& req);

void startRomBrowserWorkers(RomBrowser& browser);
void stopRomBrowserWorkers(RomBrowser& browser);

// Platform list.
void requestPlatformList(App& app);
void pollPlatformList(App& app);

// Open the highlighted platform: from cache when fresh, otherwise probe or fetch in the background.
void openSelectedPlatform(App& app);
void pollRomFetch(App& app);

// B on PLATFORMS while a ROM list is loading: drop the request and stay put.
// Caller holds status.mutex.
void cancelRomFetchLocked(App& app);
// Leaving for the ACCOUNT view: ignore every result still in flight.
void abandonLibraryRequests(App& app);
// Drop all loaded and cached ROM lists (after a server or account change).
void forgetLoadedRoms(App& app);

// Search (source/app/rom_search.cpp). Minus on ROMS edits the search text; large platforms are
// searched on the server, and pollRemoteSearch applies the results.
void editRomSearch(App& app);
void pollRemoteSearch(App& app);

} // namespace romm
