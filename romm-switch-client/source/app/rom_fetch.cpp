#include "romm/api.hpp"
#include "romm/app/rom_browser.hpp"
#include "romm/logger.hpp"

#include <algorithm>

// The ROM browser's background jobs. They run on worker threads and touch no App state: each takes
// a request and returns a result for the UI thread to apply.
namespace romm {

namespace {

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

} // namespace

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

} // namespace romm
