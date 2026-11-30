#include "romm/app/rom_browser.hpp"

#include "romm/api.hpp"
#include "romm/app/app.hpp"
#include "romm/logger.hpp"
#include "romm/network.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <optional>
#include <unordered_set>

namespace romm {

namespace {

constexpr int kTraceFramesAfterNavigation = 8;

void submitRomFetch(App& app, RomFetchRequest req, const char* busyWhat, bool startNewGeneration) {
    req.config = app.session.snapshot();
    {
        std::lock_guard<std::mutex> lock(app.status.mutex);
        if (startNewGeneration) {
            app.status.romFetchGeneration++;
        }
        req.generation = app.status.romFetchGeneration;
        setNetBusyLocked(app.status, busyWhat, SDL_GetTicks());
    }
    if (req.mode == RomFetchRequest::Mode::Probe) {
        logLine("Queued ROM identifiers probe id=" + req.pid);
    } else {
        logLine("Queued ROM page fetch id=" + req.pid + " offset=" + std::to_string(req.offset) +
                " limit=" + std::to_string(req.limit));
    }
    app.browser.romFetchJobs.submit(req);
}

RomFetchRequest pageRequest(const std::string& pid, const std::string& slug, const std::string& name, size_t offset,
                            size_t limit) {
    RomFetchRequest req;
    req.mode = RomFetchRequest::Mode::Page;
    req.pid = pid;
    req.slug = slug;
    req.name = name;
    req.offset = offset;
    req.limit = limit;
    return req;
}

RomFetchRequest probeRequest(const std::string& pid, const std::string& slug, const std::string& name,
                             const std::string& cachedDigest) {
    RomFetchRequest req;
    req.mode = RomFetchRequest::Mode::Probe;
    req.pid = pid;
    req.slug = slug;
    req.name = name;
    req.cachedIdentifierDigest = cachedDigest;
    return req;
}

// Keep the cache to its size limit by dropping the least recently fetched list.
void pruneOtherPlatforms(RomBrowser& browser) {
    auto& cache = browser.otherPlatforms;
    while (cache.size() > kPlatformRomsCacheMaxEntries) {
        auto oldest = std::min_element(cache.begin(), cache.end(), [](const auto& a, const auto& b) {
            return a.second.fetchedAtMs < b.second.fetchedAtMs;
        });
        cache.erase(oldest);
    }
}

// Before replacing the current platform's ROMs with `nextPid`'s, keep them for a quick return.
// Caller holds status.mutex.
void stashCurrentPlatformLocked(App& app, const std::string& nextPid) {
    Status& status = app.status;
    if (status.currentPlatformId.empty() || status.currentPlatformId == nextPid || status.romsAll.empty()) {
        return;
    }
    CachedPlatformRoms keep;
    keep.games = std::move(status.romsAll);
    keep.slug = status.currentPlatformSlug;
    keep.name = status.currentPlatformName;
    keep.identifierDigest = app.browser.currentIdentifierDigest;
    keep.fetchedAtMs = app.browser.currentFetchedAtMs;
    app.browser.otherPlatforms[status.currentPlatformId] = std::move(keep);
    pruneOtherPlatforms(app.browser);
}

// Make a cached list the current platform and show it. The cache entry is removed.
// Caller holds status.mutex and sets currentIdentifierDigest.
void showCachedPlatformLocked(App& app, std::unordered_map<std::string, CachedPlatformRoms>::iterator cached,
                              const std::string& pid, const std::string& slug, const std::string& name,
                              uint32_t nowMs) {
    // Take the entry out before stashing the current platform: the stash inserts into the cache
    // and prunes it, which can erase this very entry.
    CachedPlatformRoms entry = std::move(cached->second);
    app.browser.otherPlatforms.erase(cached);

    Status& status = app.status;
    stashCurrentPlatformLocked(app, pid);
    status.romsAll = std::move(entry.games);
    status.romsAllRevision++;
    rebuildVisibleRomsLocked(app, true);
    status.currentPlatformId = pid;
    status.currentPlatformSlug = entry.slug.empty() ? slug : entry.slug;
    status.currentPlatformName = entry.name.empty() ? name : entry.name;
    status.currentView = Status::View::ROMS;
    app.browser.currentFetchedAtMs = nowMs;
}

// Decide how to open `pid` when no fetch is running. Returns nullopt when a cached list was
// shown straight away, otherwise the request to send. Caller holds status.mutex.
std::optional<RomFetchRequest> openFromCacheOrPlanFetchLocked(App& app, const std::string& pid, const std::string& slug,
                                                              const std::string& name, uint32_t nowMs) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    if (status.currentPlatformId == pid && !status.romsAll.empty()) {
        if (nowMs - browser.currentFetchedAtMs <= kPlatformRomsCacheTtlMs) {
            status.currentView = Status::View::ROMS;
            return std::nullopt;
        }
        if (!browser.currentIdentifierDigest.empty()) {
            return probeRequest(pid, slug, name, browser.currentIdentifierDigest);
        }
    }
    auto cached = browser.otherPlatforms.find(pid);
    if (cached != browser.otherPlatforms.end()) {
        const bool fresh = nowMs - cached->second.fetchedAtMs <= kPlatformRomsCacheTtlMs;
        if (fresh && !cached->second.games.empty()) {
            const std::string digest = cached->second.identifierDigest;
            showCachedPlatformLocked(app, cached, pid, slug, name, nowMs);
            browser.currentIdentifierDigest = digest;
            return std::nullopt;
        }
        if (!cached->second.identifierDigest.empty()) {
            return probeRequest(pid, slug, name, cached->second.identifierDigest);
        }
        browser.otherPlatforms.erase(cached);
    }
    return pageRequest(pid, slug, name, 0, kRomsFirstPageLimit);
}

// What the UI thread logs once a ROM fetch result has been applied.
struct AppliedRomFetch {
    bool shown{false};
    bool failed{false};
    size_t count{0};
    std::string firstTitle;
    std::string error;
    std::optional<RomFetchRequest> nextRequest;
};

// The cached list was confirmed current: show it. Returns false if nothing usable is cached.
bool showProbedListLocked(App& app, const RomFetchResult& done) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    const uint32_t nowMs = SDL_GetTicks();
    if (status.currentPlatformId == done.req.pid && !status.romsAll.empty()) {
        status.currentView = Status::View::ROMS;
        browser.currentFetchedAtMs = nowMs;
        if (!done.identifierDigest.empty()) {
            browser.currentIdentifierDigest = done.identifierDigest;
        }
        return true;
    }
    auto cached = browser.otherPlatforms.find(done.req.pid);
    if (cached == browser.otherPlatforms.end() || cached->second.games.empty()) {
        return false;
    }
    const std::string digest = !done.identifierDigest.empty() ? done.identifierDigest : cached->second.identifierDigest;
    showCachedPlatformLocked(app, cached, done.req.pid, done.req.slug, done.req.name, nowMs);
    browser.currentIdentifierDigest = digest;
    return true;
}

void applyProbeResultLocked(App& app, const RomFetchResult& done, AppliedRomFetch& applied) {
    Status& status = app.status;
    if (done.probeFailed) {
        logLine("ROM identifiers probe failed; falling back to full fetch: " + done.error);
    }
    if (done.probeUnchanged && showProbedListLocked(app, done)) {
        clearNetBusyLocked(status);
        applied.shown = true;
        applied.count = status.romsAll.size();
        if (!status.romsAll.empty()) {
            applied.firstTitle = status.romsAll[0].title;
        }
        return;
    }
    applied.nextRequest = pageRequest(done.req.pid, done.req.slug, done.req.name, 0, kRomsFirstPageLimit);
    status.netBusyWhat = "Fetching ROMs...";
}

void applyFetchErrorLocked(App& app, const RomFetchResult& done, AppliedRomFetch& applied) {
    Status& status = app.status;
    clearNetBusyLocked(status);
    if (done.offset != 0) {
        // The list is already on screen; a later page failing only leaves it short.
        logLine("Background ROM page fetch failed offset=" + std::to_string(done.offset) + ": " + done.error);
        return;
    }
    applied.failed = true;
    applied.error = done.error;
    status.currentView = Status::View::ERROR;
    status.lastError = done.error;
    status.lastErrorInfo =
        done.errorInfo.code == ErrorCode::None ? classifyError(done.error, ErrorCategory::Network) : done.errorInfo;
    explainIfOffline(status.lastErrorInfo);
}

void applyFirstPageLocked(App& app, RomFetchResult& done, AppliedRomFetch& applied) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    applied.count = done.games.size();
    if (!done.games.empty()) {
        applied.firstTitle = done.games[0].title;
    }
    const uint32_t nowMs = SDL_GetTicks();
    stashCurrentPlatformLocked(app, done.req.pid);
    status.romsAll = std::move(done.games);
    status.romsAllRevision++;
    rebuildVisibleRomsLocked(app, true);
    status.currentPlatformId = done.req.pid;
    status.currentPlatformSlug = done.req.slug;
    status.currentPlatformName = done.req.name;
    browser.currentFetchedAtMs = nowMs;
    if (!done.identifierDigest.empty()) {
        browser.currentIdentifierDigest = done.identifierDigest;
    }
    status.currentView = Status::View::ROMS;
    browser.remoteSearch.clear();
    browser.nextPageOffset = done.nextOffset;
    browser.nextPageLimit = kRomsNextPageLimit;
    if (done.hasMore) {
        setNetBusyLocked(status, "Loading remaining ROMs...", SDL_GetTicks());
        applied.nextRequest =
            pageRequest(done.req.pid, done.req.slug, done.req.name, browser.nextPageOffset, browser.nextPageLimit);
    } else {
        clearNetBusyLocked(status);
    }
    applied.shown = true;
}

// Later pages are appended, skipping ROMs already in the list.
void applyNextPageLocked(App& app, RomFetchResult& done, AppliedRomFetch& applied) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    const size_t before = status.romsAll.size();
    std::unordered_set<std::string> seenIds;
    seenIds.reserve(status.romsAll.size() + done.games.size());
    for (const auto& g : status.romsAll) {
        seenIds.insert(g.id);
    }
    for (auto& g : done.games) {
        if (seenIds.insert(g.id).second) {
            status.romsAll.push_back(std::move(g));
        }
    }
    status.romsAllRevision++;
    applied.count = status.romsAll.size() - before;
    if (done.hasMore) {
        browser.nextPageOffset = done.nextOffset;
        applied.nextRequest =
            pageRequest(done.req.pid, done.req.slug, done.req.name, browser.nextPageOffset, browser.nextPageLimit);
        setNetBusyLocked(status, "Loading remaining ROMs...", SDL_GetTicks());
    } else {
        clearNetBusyLocked(status);
    }
    applied.shown = true;
}

} // namespace

void startRomBrowserWorkers(RomBrowser& browser) {
    browser.platformJobs.start([](const PlatformListRequest& req) {
        PlatformListResult result;
        result.generation = req.generation;
        result.ok = fetchPlatformList(req.config, result.platforms, result.error, &result.info);
        return result;
    });
    browser.romFetchJobs.start(runRomFetch);
    browser.remoteSearchJobs.start(runRemoteSearch, kRemoteSearchCoalesceMs);
}

void stopRomBrowserWorkers(RomBrowser& browser) {
    browser.platformJobs.stop();
    browser.romFetchJobs.stop();
    browser.remoteSearchJobs.stop();
}

void requestPlatformList(App& app) {
    ++app.browser.platformGeneration;
    {
        std::lock_guard<std::mutex> lock(app.status.mutex);
        setNetBusyLocked(app.status, "Connecting to RomM...", SDL_GetTicks());
    }
    app.browser.platformJobs.submit({app.session.snapshot(), app.browser.platformGeneration});
}

void pollPlatformList(App& app) {
    auto result = app.browser.platformJobs.pollResult();
    if (!result || result->generation != app.browser.platformGeneration) {
        return;
    }
    Status& status = app.status;
    std::lock_guard<std::mutex> lock(status.mutex);
    clearNetBusyLocked(status);
    if (result->ok) {
        logLine("Platforms loaded: " + std::to_string(result->platforms.size()));
        status.platforms = std::move(result->platforms);
        status.selectedPlatformIndex = 0;
        status.currentView = Status::View::PLATFORMS;
        return;
    }
    logLine("Platform load failed: " + result->error);
    status.lastError = result->error;
    status.lastErrorInfo = result->info;
    status.currentView = Status::View::ACCOUNT;
    const bool rejected = result->info.category == ErrorCategory::Auth;
    std::string message = "Cannot connect to RomM. Check the server URL and connection.";
    if (rejected) {
        message = "RomM rejected the saved login. Press A to pair again.";
    } else if (!internetConnected()) {
        message = kNotConnectedMessage;
    }
    app.account.showError(message, rejected);
}

void openSelectedPlatform(App& app) {
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    std::string pid;
    std::string slug;
    std::string name;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        const int sel = status.selectedPlatformIndex;
        if (sel >= 0 && sel < static_cast<int>(status.platforms.size())) {
            const Platform& platform = status.platforms[static_cast<size_t>(sel)];
            pid = platform.id;
            slug = platform.slug;
            name = platform.name;
        }
    }
    if (pid.empty()) {
        logLine("Select on PLATFORMS but index out of range.");
        return;
    }

    std::optional<RomFetchRequest> fetch;
    const uint32_t nowMs = SDL_GetTicks();
    if (!browser.romFetchJobs.busy()) {
        std::lock_guard<std::mutex> lock(status.mutex);
        browser.remoteSearch.clear();
        fetch = openFromCacheOrPlanFetchLocked(app, pid, slug, name, nowMs);
    } else {
        // Another platform is still loading; replace that request with this one.
        fetch = pageRequest(pid, slug, name, 0, kRomsFirstPageLimit);
    }
    app.viewChangedThisFrame = true;
    if (!fetch) {
        app.render.traceNextFrames(kTraceFramesAfterNavigation);
        logLine("ROM fetch cache hit for platform id=" + pid);
        return;
    }

    const bool isProbe = fetch->mode == RomFetchRequest::Mode::Probe;
    const char* busyWhat =
        isProbe ? "Checking changes..." : (browser.romFetchJobs.busy() ? "Switching platform..." : "Fetching ROMs...");
    if (!isProbe) {
        browser.nextPageOffset = 0;
    }
    submitRomFetch(app, *fetch, busyWhat, true);
}

void pollRomFetch(App& app) {
    auto done = app.browser.romFetchJobs.pollResult();
    if (!done) {
        return;
    }
    Status& status = app.status;
    AppliedRomFetch applied;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (done->req.generation != status.romFetchGeneration) {
            // Superseded or cancelled. Only clear the spinner if nothing else is loading.
            if (!app.browser.romFetchJobs.busy() && !app.browser.remoteSearch.inFlight) {
                clearNetBusyLocked(status);
            }
        } else if (done->probeOnly) {
            applyProbeResultLocked(app, *done, applied);
        } else if (!done->ok) {
            applyFetchErrorLocked(app, *done, applied);
        } else if (done->offset == 0) {
            applyFirstPageLocked(app, *done, applied);
        } else {
            applyNextPageLocked(app, *done, applied);
        }
    }
    if (applied.nextRequest) {
        const RomFetchRequest& next = *applied.nextRequest;
        submitRomFetch(app, next, next.offset == 0 ? "Fetching ROMs..." : "Loading remaining ROMs...", false);
    }
    if (applied.failed) {
        logLine("Failed to fetch ROMs: " + applied.error);
    } else if (applied.shown) {
        app.render.traceNextFrames(kTraceFramesAfterNavigation);
        logLine("Fetched ROMs count=" + std::to_string(applied.count) +
                (applied.firstTitle.empty() ? "" : " first=" + applied.firstTitle));
    }
}

void cancelRomFetchLocked(App& app) {
    app.status.romFetchGeneration++;
    clearNetBusyLocked(app.status);
    app.browser.remoteSearch.inFlight = false;
    app.browser.romFetchJobs.clearPending();
    app.browser.remoteSearchJobs.clearPending();
    logLine("Cancelled ROM fetch.");
}

void abandonLibraryRequests(App& app) {
    ++app.browser.platformGeneration;
    ++app.status.romFetchGeneration;
    ++app.browser.remoteSearch.generation;
    app.browser.romFetchJobs.clearPending();
    app.browser.remoteSearchJobs.clearPending();
    app.browser.remoteSearch.inFlight = false;
}

void forgetLoadedRoms(App& app) {
    app.browser.otherPlatforms.clear();
    app.status.roms.clear();
    app.status.romsAll.clear();
    app.status.romsRevision++;
    app.status.romsAllRevision++;
}

} // namespace romm
