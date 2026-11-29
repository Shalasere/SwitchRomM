#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/models.hpp"
#include <string>
#include <atomic>
#include <functional>

namespace romm {
struct Status;

struct HttpResponse {
    int statusCode = 0;
    std::string statusText;
    std::string headersRaw;
    std::string body;
};

struct GamesPage {
    std::vector<Game> games;
    size_t offset{0};
    size_t limit{0};
    size_t total{0};
    bool totalKnown{false};
    bool hasMore{false};
};

// HTTP/JSON API client (http only; no redirects/chunked streaming).
bool fetchPlatformList(const Config& cfg, std::vector<Platform>& outPlatforms, std::string& outError,
                       ErrorInfo* outInfo = nullptr);
bool fetchPlatforms(const Config& cfg, Status& status, std::string& outError, ErrorInfo* outInfo = nullptr);
bool fetchGamesForPlatform(const Config& cfg, const std::string& platformId, Status& status, std::string& outError,
                           ErrorInfo* outInfo = nullptr);
bool fetchGamesPageForPlatform(const Config& cfg, const std::string& platformId, size_t offset, size_t limit,
                               GamesPage& outPage, std::string& outError, ErrorInfo* outInfo = nullptr);
bool fetchRomsIdentifiersDigest(const Config& cfg, const std::string& platformId, std::string& outDigest,
                                std::string& outError, ErrorInfo* outInfo = nullptr);
bool fetchPlatformsIdentifiersDigest(const Config& cfg, std::string& outDigest, std::string& outError,
                                     ErrorInfo* outInfo = nullptr);
bool searchGamesRemote(const Config& cfg, const std::string& platformId, const std::string& query, size_t limit,
                       std::vector<Game>& outGames, std::string& outError, ErrorInfo* outInfo = nullptr);
bool fetchBinary(const Config& cfg, const std::string& url, std::string& outData, std::string& outError,
                 ErrorInfo* outInfo = nullptr);
// cancel (optional): checked between retries and passed to the transfer, so a stop request ends the call promptly.
bool enrichGameWithFiles(const Config& cfg, Game& g, std::string& outError, ErrorInfo* outInfo = nullptr,
                         std::atomic<bool>* cancel = nullptr);
// Shared URL parser (http:// and https://).
bool parseHttpUrl(const std::string& url, std::string& host, std::string& portStr, std::string& path, std::string& err);
// Exposed for tests and downloader reuse.
bool decodeChunkedBody(const std::string& body, std::string& decoded);

// Stream an HTTP request body to a sink without buffering the whole payload in memory.
// Note: In UNIT_TEST builds this is stubbed and not executed over the network.
bool httpRequestStream(const std::string& method, const std::string& url,
                       const std::vector<std::pair<std::string, std::string>>& extraHeaders, int timeoutSec,
                       struct HttpResponse& resp, const std::function<bool(const char*, size_t)>& onData,
                       std::string& err);

#ifdef UNIT_TEST
// Test helper: parse a raw HTTP response string and stream its body to a sink.
bool httpRequestStreamMock(const std::string& rawResponse, HttpResponse& resp,
                           const std::function<bool(const char*, size_t)>& onData, std::string& err);
#endif

} // namespace romm
