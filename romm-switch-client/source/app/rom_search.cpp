#include "romm/app/app.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/app/software_keyboard.hpp"
#include "romm/logger.hpp"
#include "romm/text.hpp"

#include <SDL2/SDL.h>

// Searching a platform's ROMs: the query is edited on the console's keyboard; small platforms
// filter the list already loaded, large ones ask the server.
namespace romm {

namespace {

constexpr size_t kSearchQueryMaxBytes = 256;

void submitRemoteSearch(App& app, RemoteSearchRequest req) {
    req.config = app.session.snapshot();
    {
        std::lock_guard<std::mutex> lock(app.status.mutex);
        RemoteSearch& search = app.browser.remoteSearch;
        search.generation++;
        req.generation = search.generation;
        search.inFlight = true;
        setNetBusyLocked(app.status, "Remote search...", SDL_GetTicks());
    }
    logLine("Queued remote search query=\"" + req.query + "\"");
    app.browser.remoteSearchJobs.submit(req);
}

} // namespace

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
