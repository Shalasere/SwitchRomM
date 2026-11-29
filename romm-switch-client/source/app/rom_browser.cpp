#include "romm/app/rom_browser.hpp"

#include "romm/api.hpp"
#include "romm/app/app.hpp"
#include "romm/app/software_keyboard.hpp"
#include "romm/logger.hpp"
#include "romm/network.hpp"
#include "romm/text.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <optional>
#include <unordered_set>

namespace romm {

namespace {

constexpr int kTraceFramesAfterNavigation = 8;
constexpr size_t kSearchQueryMaxBytes = 256;

// Some RomM versions ignore the platform filter and return every ROM. If any ROM names a
// different platform, keep only the ones that match (or name none).
template <typename Field>
void dropOtherPlatforms(std::vector<Game>& games, const std::string& wanted, Field field, const char* label) {
    if (wanted.empty()) {
        return;
    }
    const bool anyOther = std::any_of(games.begin(), games.end(), [&](const Game& g) {
        const std::string& value = g.*field;
        return !value.empty() && value != wanted;
    });
    if (!anyOther) {
        return;
    }
    const size_t before = games.size();
    games.erase(std::remove_if(games.begin(), games.end(),
                               [&](const Game& g) {
                                   const std::string& value = g.*field;
                                   return !value.empty() && value != wanted;
                               }),
                games.end());
    logLine(std::string("Client-side filtered ROMs by ") + label + ": " + std::to_string(before) + " -> " +
            std::to_string(games.size()));
}

RomFetchResult probeRomList(const RomFetchRequest& req) {
    RomFetchResult out;
    out.req = req;
    out.probeOnly = true;
    out.ok = true; // a failed probe is not an error: the caller falls back to a full fetch
    std::string digest;
    std::string err;
    ErrorInfo errInfo;
    if (!fetchRomsIdentifiersDigest(req.config, req.pid, digest, err, &errInfo)) {
        out.probeFailed = true;
        out.error = err;
        out.errorInfo = errInfo;
        return out;
    }
    out.identifierDigest = digest;
    out.probeUnchanged = !digest.empty() && digest == req.cachedIdentifierDigest;
    return out;
}

RomFetchResult fetchRomPage(const RomFetchRequest& req) {
    RomFetchResult out;
    out.req = req;
    std::string err;
    ErrorInfo errInfo;
    GamesPage page;
    if (!fetchGamesPageForPlatform(req.config, req.pid, req.offset, req.limit, page, err, &errInfo)) {
        out.ok = false;
        out.error = err;
        out.errorInfo = errInfo;
        return out;
    }

    // The server's offset advances by what it sent, before any client-side filtering below.
    const size_t receivedCount = page.games.size();
    std::vector<Game> games = std::move(page.games);
    dropOtherPlatforms(games, req.pid, &Game::platformId, "platform_id");
    dropOtherPlatforms(games, req.slug, &Game::platformSlug, "platform_slug");
    if (!req.slug.empty()) {
        for (auto& g : games) {
            if (g.platformSlug.empty()) {
                g.platformSlug = req.slug;
            }
        }
    }

    // Remember the list's digest with the first page so a later visit can probe for changes.
    if (req.offset == 0) {
        std::string digest;
        std::string digestErr;
        if (fetchRomsIdentifiersDigest(req.config, req.pid, digest, digestErr, nullptr)) {
            out.identifierDigest = digest;
        }
    }

    out.ok = true;
    out.offset = page.offset;
    out.limit = page.limit;
    out.hasMore = page.hasMore;
    out.nextOffset = page.offset + receivedCount;
    out.total = page.total;
    out.totalKnown = page.totalKnown;
    out.games = std::move(games);
    return out;
}

RomFetchResult runRomFetch(const RomFetchRequest& req) {
    return req.mode == RomFetchRequest::Mode::Probe ? probeRomList(req) : fetchRomPage(req);
}

RemoteSearchResult runRemoteSearch(const RemoteSearchRequest& req) {
    RemoteSearchResult out;
    out.req = req;
    std::string err;
    ErrorInfo info;
    if (!searchGamesRemote(req.config, req.pid, req.query, req.limit, out.games, err, &info)) {
        out.ok = false;
        out.error = err;
        out.errorInfo = info;
        return out;
    }
    out.ok = true;
    return out;
}

void setNetBusyLocked(Status& status, const char* what) {
    status.netBusy.store(true);
    status.netBusySinceMs.store(SDL_GetTicks());
    status.netBusyWhat = what;
}

void clearNetBusyLocked(Status& status) {
    status.netBusy.store(false);
    status.netBusyWhat.clear();
}

void submitRomFetch(App& app, RomFetchRequest req, const char* busyWhat, bool startNewGeneration) {
    req.config = app.session.snapshot();
    {
        std::lock_guard<std::mutex> lock(app.status.mutex);
        if (startNewGeneration) {
            app.status.romFetchGeneration++;
        }
        req.generation = app.status.romFetchGeneration;
        setNetBusyLocked(app.status, busyWhat);
    }
    if (req.mode == RomFetchRequest::Mode::Probe) {
        logLine("Queued ROM identifiers probe id=" + req.pid);
    } else {
        logLine("Queued ROM page fetch id=" + req.pid + " offset=" + std::to_string(req.offset) +
                " limit=" + std::to_string(req.limit));
    }
    app.browser.romFetchJobs.submit(req);
}

void submitRemoteSearch(App& app, RemoteSearchRequest req) {
    req.config = app.session.snapshot();
    {
        std::lock_guard<std::mutex> lock(app.status.mutex);
        RemoteSearch& search = app.browser.remoteSearch;
        search.generation++;
        req.generation = search.generation;
        search.inFlight = true;
        setNetBusyLocked(app.status, "Remote search...");
    }
    logLine("Queued remote search query=\"" + req.query + "\"");
    app.browser.remoteSearchJobs.submit(req);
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
        setNetBusyLocked(status, "Loading remaining ROMs...");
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
        setNetBusyLocked(status, "Loading remaining ROMs...");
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
        app.status.netBusy = true;
        app.status.netBusyWhat = "Connecting to RomM...";
        app.status.netBusySinceMs = SDL_GetTicks();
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

void pollRemoteSearch(App& app) {
    auto done = app.browser.remoteSearchJobs.pollResult();
    if (!done) {
        return;
    }
    Status& status = app.status;
    RomBrowser& browser = app.browser;
    RemoteSearch& search = browser.remoteSearch;
    std::lock_guard<std::mutex> lock(status.mutex);
    if (done->req.generation != search.generation) {
        if (!browser.romFetchJobs.busy() && !search.inFlight) {
            clearNetBusyLocked(status);
        }
        return;
    }
    search.inFlight = false;
    const bool stillWanted = !done->req.query.empty() && done->req.pid == status.currentPlatformId &&
                             done->req.query == status.romSearchQuery;
    if (done->ok && stillWanted) {
        search.games = std::move(done->games);
        search.active = true;
        search.query = done->req.query;
        search.platformId = done->req.pid;
        search.revision++;
        status.romListOptionsRevision++;
        logLine("Remote search applied results=" + std::to_string(search.games.size()));
    } else if (!done->ok) {
        logLine("Remote search failed, using local index: " + done->error);
        search.clear();
        status.romListOptionsRevision++;
    }
    if (!browser.romFetchJobs.busy()) {
        clearNetBusyLocked(status);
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

void editRomSearch(App& app) {
    Status& status = app.status;
    std::string currentQuery;
    std::string platformId;
    size_t romCount = 0;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (status.currentView != Status::View::ROMS) {
            return;
        }
        currentQuery = status.romSearchQuery;
        platformId = status.currentPlatformId;
        romCount = status.romsAll.size();
    }
    std::string query = currentQuery;
    if (!promptForText("ROM Search", "Enter title text (blank clears filter)", query, kSearchQueryMaxBytes)) {
        return;
    }
    query = normalizeSearchText(query);
    if (query == currentQuery) {
        return;
    }
    // Large platforms search on the server; smaller ones filter the list already loaded.
    const bool searchServer = !query.empty() && !platformId.empty() && romCount >= kRemoteSearchThreshold;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.romSearchQuery = query;
        status.romListOptionsRevision++;
        status.selectedRomIndex = 0;
        if (!searchServer) {
            app.browser.remoteSearch.clear();
        }
    }
    if (searchServer) {
        RemoteSearchRequest req;
        req.pid = platformId;
        req.query = query;
        req.limit = kRemoteSearchLimit;
        submitRemoteSearch(app, req);
    }
    logLine("ROM search updated: " + (query.empty() ? std::string("<cleared>") : query));
}

} // namespace romm
