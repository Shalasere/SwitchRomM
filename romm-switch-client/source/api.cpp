#include "romm/auth.hpp"
#include "romm/api.hpp"
#include "romm/status.hpp"
#include "romm/logger.hpp"
#include "romm/util.hpp"
#include "romm/http_common.hpp"
#include "romm/api_json.hpp"
// HTTP transport is shared with downloads and cover fetches.

#ifdef __SWITCH__
#include <switch.h>
#else
#include <chrono>
#include <thread>

static void svcSleepThread(int64_t ns) {
    std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
}
#endif
#include <string>
#include <vector>
#include <cstdlib>
#include <sstream>
#include <cctype>
#include <functional>
#include <cerrno>
#include <algorithm>

namespace romm {

namespace {
constexpr int64_t kRetryDelayFastNs = 250'000'000LL;   // 250ms
constexpr int64_t kRetryDelaySlowNs = 1'000'000'000LL; // 1s
constexpr size_t kDefaultApiPageLimit = 300;
constexpr size_t kDefaultRemoteSearchLimit = 250;
} // namespace

bool parseHttpUrl(const std::string& url, std::string& host, std::string& portStr, std::string& path,
                  std::string& err) {
    bool https = false;
    size_t schemeLen = 0;
    if (url.rfind("http://", 0) == 0) {
        https = false;
        schemeLen = 7;
    } else if (url.rfind("https://", 0) == 0) {
        https = true;
        schemeLen = 8;
    } else {
        err = "URL must start with http:// or https://";
        return false;
    }

    std::string rest = url.substr(schemeLen);
    std::string hostport;
    auto slash = rest.find('/');
    if (slash == std::string::npos) {
        hostport = rest;
        path = "/";
    } else {
        hostport = rest.substr(0, slash);
        path = rest.substr(slash); // includes '/'
    }

    host = hostport;
    portStr = https ? "443" : "80";
    auto colon = hostport.find(':');
    if (colon != std::string::npos) {
        host = hostport.substr(0, colon);
        portStr = hostport.substr(colon + 1);
        if (portStr.empty()) {
            portStr = https ? "443" : "80";
        }
    }

    if (host.empty()) {
        err = "Bad URL: missing host";
        return false;
    }
    if (path.empty()) {
        path = "/";
    }

    return true;
}

bool decodeChunkedBody(const std::string& body, std::string& decoded) {
    decoded.clear();
    size_t pos = 0;
    while (pos < body.size()) {
        size_t lineEnd = body.find("\r\n", pos);
        if (lineEnd == std::string::npos) {
            // malformed
            return false;
        }
        std::string lenLine = body.substr(pos, lineEnd - pos);
        // strip optional chunk extensions
        auto sc = lenLine.find(';');
        if (sc != std::string::npos) {
            lenLine = lenLine.substr(0, sc);
        }
        // trim spaces
        while (!lenLine.empty() && isspace(static_cast<unsigned char>(lenLine.front()))) {
            lenLine.erase(lenLine.begin());
        }
        while (!lenLine.empty() && isspace(static_cast<unsigned char>(lenLine.back()))) {
            lenLine.pop_back();
        }

        char* endptr = nullptr;
        errno = 0;
        long chunkSize = std::strtol(lenLine.c_str(), &endptr, 16);
        bool badNumber = (endptr == lenLine.c_str()) || (errno == ERANGE);
        if (badNumber) {
            return false;
        }
        if (chunkSize == 0) {
            // Require trailing CRLF after the zero-size chunk.
            if (lineEnd + 4 > body.size()) {
                return false;
            }
            if (body[lineEnd + 2] != '\r' || body[lineEnd + 3] != '\n') {
                return false;
            }
            return true;
        }
        pos = lineEnd + 2; // skip CRLF
        if (pos + static_cast<size_t>(chunkSize) > body.size()) {
            // incomplete chunk
            return false;
        }
        decoded.append(body, pos, static_cast<size_t>(chunkSize));
        pos += static_cast<size_t>(chunkSize);
        // skip trailing CRLF after chunk data
        if (pos + 2 > body.size()) {
            return false;
        }
        if (body[pos] != '\r' || body[pos + 1] != '\n') {
            return false;
        }
        pos += 2;
    }
    return true;
}

constexpr size_t kMaxBufferedResponseBytes = 32 * 1024 * 1024;

#ifndef UNIT_TEST
// Low-level HTTP request: no JSON assumptions.
// Returns true if we got *any* HTTP response (even 4xx/5xx).
// resp.statusCode will be 0 on protocol/parse failure.
bool httpRequest(const std::string& method, const std::string& url,
                 const std::vector<std::pair<std::string, std::string>>& extraHeaders, int timeoutSec,
                 HttpResponse& resp, std::string& err, std::atomic<bool>* cancel = nullptr) {
    HttpRequestOptions options;
    options.timeoutSec = timeoutSec;
    options.keepAlive = true;
    options.decodeChunked = true;
    options.cancelRequested = cancel;
    // Buffered in memory: API pages and cover images. Generous for a large library page, small
    // enough that a misbehaving server cannot exhaust the console's memory.
    options.maxBodyBytes = kMaxBufferedResponseBytes;

    HttpTransaction tx;
    if (!romm::httpRequestBuffered(method, url, extraHeaders, options, tx, err)) {
        return false;
    }
    resp = HttpResponse{};
    resp.statusCode = tx.parsed.statusCode;
    resp.statusText = tx.parsed.statusText;
    resp.headersRaw = tx.parsed.headersRaw;
    resp.body = std::move(tx.body);
    return true;
}

#else
// Stubbed httpRequest for UNIT_TEST builds (network not exercised).
bool httpRequest(const std::string&, const std::string&, const std::vector<std::pair<std::string, std::string>>&, int,
                 HttpResponse&, std::string& err, std::atomic<bool>* = nullptr) {
    err = "httpRequest not available in UNIT_TEST build";
    return false;
}

// Test helper: simulate streaming from a raw HTTP response string.
bool httpRequestStreamMock(const std::string& rawResponse, HttpResponse& resp,
                           const std::function<bool(const char*, size_t)>& sink, std::string& err) {
    resp = HttpResponse{};
    auto hdrEnd = rawResponse.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        err = "Malformed response";
        return false;
    }
    std::string headerBlock = rawResponse.substr(0, hdrEnd);
    std::string body = rawResponse.substr(hdrEnd + 4);

    auto firstCrLf = headerBlock.find("\r\n");
    if (firstCrLf == std::string::npos) {
        err = "Malformed status line";
        return false;
    }
    resp.headersRaw = headerBlock.substr(firstCrLf + 2);
    std::string statusLine = headerBlock.substr(0, firstCrLf);
    if (!statusLine.empty() && statusLine.back() == '\r') {
        statusLine.pop_back();
    }
    std::istringstream sl(statusLine);
    std::string httpVer;
    sl >> httpVer >> resp.statusCode;
    std::getline(sl, resp.statusText);
    if (!resp.statusText.empty() && resp.statusText.front() == ' ') {
        resp.statusText.erase(resp.statusText.begin());
    }

    // Parse headers: reject chunked, track content-length for short-read detection.
    uint64_t contentLength = 0;
    std::istringstream hs(headerBlock.substr(firstCrLf + 2));
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
            val.erase(val.begin());
        }
        std::string keyLower = key;
        for (auto& c : keyLower) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (keyLower == "transfer-encoding" && val.find("chunked") != std::string::npos) {
            err = "Chunked not supported in mock";
            return false;
        } else if (keyLower == "content-length") {
            contentLength = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
        }
    }

    if (!body.empty()) {
        if (!sink(body.data(), body.size())) {
            err = "Sink aborted";
            return false;
        }
        // Only enforce short-read if a body was present; header-only mocks (preflight) are allowed.
        if (contentLength > 0 && body.size() < contentLength) {
            err = "Short read";
            return false;
        }
    }
    return true;
}
#endif

static std::string headerValue(const std::string& headersRaw, const std::string& wantedLower) {
    std::istringstream hs(headersRaw);
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, colon);
        for (auto& c : key) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (key != wantedLower) {
            continue;
        }
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
            val.erase(val.begin());
        }
        return val;
    }
    return {};
}

static bool shouldRetryHttpStatus(int status) {
    return status == 408 || status == 425 || status == 429 || (status >= 500 && status <= 599);
}

static std::string buildHttpFailure(const HttpResponse& resp) {
    std::string err =
        "HTTP " + std::to_string(resp.statusCode) + (resp.statusText.empty() ? "" : (" " + resp.statusText));
    if (resp.statusCode >= 300 && resp.statusCode < 400) {
        std::string location = headerValue(resp.headersRaw, "location");
        if (!location.empty()) {
            err += " redirect to " + location +
                   ". Only a redirect to https on the same server is followed; set the server URL to the address "
                   "RomM uses.";
        } else {
            err += " redirect. Only a redirect to https on the same server is followed; set the server URL to the "
                   "address RomM uses.";
        }
    }
    if (!resp.body.empty()) {
        err += " body: " + resp.body.substr(0, resp.body.size() > 256 ? 256 : resp.body.size());
    }
    return err;
}

// Simple retry wrapper for JSON GET requests.
// Retries on transport errors/timeouts and retryable HTTP statuses (408/425/429/5xx).
static bool httpGetJsonWithRetry(const std::string& url, const std::string& authorization, int timeoutSec,
                                 HttpResponse& resp, std::string& err, std::atomic<bool>* cancel = nullptr) {
    const int maxAttempts = 3;
    std::string lastErr;
    bool hadHttpResponse = false;

    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Accept", "application/json");
    if (!authorization.empty()) {
        headers.emplace_back("Authorization", authorization);
    }

    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        if (cancel && cancel->load()) {
            err = "Cancelled";
            return false;
        }
        HttpResponse r;
        std::string e;
        if (httpRequest("GET", url, headers, timeoutSec, r, e, cancel)) {
            hadHttpResponse = true;
            resp = std::move(r);
            if (resp.statusCode >= 200 && resp.statusCode < 300) {
                return true;
            }

            lastErr = buildHttpFailure(resp);
            if (shouldRetryHttpStatus(resp.statusCode) && attempt < maxAttempts) {
                int64_t delayNs = (attempt == 1) ? kRetryDelayFastNs : kRetryDelaySlowNs;
                svcSleepThread(delayNs);
                continue;
            }
            err = lastErr;
            return false;
        }

        lastErr = e.empty() ? "HTTP transport failure" : e;
        if (attempt < maxAttempts) {
            // basic backoff: 250ms, 1s
            int64_t delayNs = (attempt == 1) ? kRetryDelayFastNs : kRetryDelaySlowNs;
            svcSleepThread(delayNs);
        }
    }

    if (hadHttpResponse) {
        err = lastErr;
    } else {
        err = "HTTP request failed after retries: " + lastErr;
    }
    return false;
}

static std::string buildPlatformRomsQuery(const std::string& serverUrl, const std::string& platformId, size_t limit,
                                          size_t offset) {
    std::string encodedPlatformId = romm::util::urlEncode(platformId);
    std::ostringstream q;
    q << serverUrl << "/api/roms?platform_ids=" << encodedPlatformId << "&platform_id=" << encodedPlatformId
      << "&with_char_index=false"
      << "&with_filter_values=false"
      << "&order_by=name&order_dir=asc"
      << "&limit=" << limit << "&offset=" << offset;
    return q.str();
}

bool fetchRomsIdentifiersDigest(const Config& cfg, const std::string& platformId, std::string& outDigest,
                                std::string& outError, ErrorInfo* outInfo) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    outDigest.clear();
    if (platformId.empty()) {
        setApiError(outError, outInfo, "Missing platform id for ROM identifiers probe.", ErrorCategory::Data);
        return false;
    }
    std::string encodedPlatformId = romm::util::urlEncode(platformId);
    std::string url =
        cfg.serverUrl + "/api/roms/identifiers?platform_ids=" + encodedPlatformId + "&platform_id=" + encodedPlatformId;
    HttpResponse resp;
    std::string err;
    if (!httpGetJsonWithRetry(url, authorizationHeader(cfg), cfg.httpTimeoutSeconds, resp, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }
    if (!parseIdentifiersDigestBody(resp.body, outDigest, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Parse);
        return false;
    }
    outError.clear();
    return true;
}

bool fetchPlatformList(const Config& cfg, std::vector<Platform>& outPlatforms, std::string& outError,
                       ErrorInfo* outInfo) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    HttpResponse resp;
    std::string err;
    if (!httpGetJsonWithRetry(cfg.serverUrl + "/api/platforms", authorizationHeader(cfg), cfg.httpTimeoutSeconds, resp,
                              err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }
    std::vector<Platform> platforms;
    if (!parsePlatforms(resp.body, platforms, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Parse);
        return false;
    }
    outPlatforms = std::move(platforms);
    outError.clear();
    return true;
}

// Compatibility adapter for callers still using the application Status model.
bool fetchPlatforms(const Config& cfg, Status& status, std::string& outError, ErrorInfo* outInfo) {
    std::vector<Platform> platforms;
    if (!fetchPlatformList(cfg, platforms, outError, outInfo)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(status.mutex);
    status.platforms = std::move(platforms);
    return true;
}

bool fetchGamesPageForPlatform(const Config& cfg, const std::string& platformId, size_t offset, size_t limit,
                               GamesPage& outPage, std::string& outError, ErrorInfo* outInfo) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    outPage = GamesPage{};
    if (platformId.empty()) {
        setApiError(outError, outInfo, "Missing platform id.", ErrorCategory::Data);
        return false;
    }
    if (limit == 0) {
        limit = kDefaultApiPageLimit;
    }

    HttpResponse resp;
    std::string err;
    std::string url = buildPlatformRomsQuery(cfg.serverUrl, platformId, limit, offset);

    if (!httpGetJsonWithRetry(url, authorizationHeader(cfg), cfg.httpTimeoutSeconds, resp, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }

    ParsedGamesPayload parsed;
    if (!parseGamesPayload(resp.body, platformId, cfg.serverUrl, parsed, err)) {
        romm::logLine("ROMs response (first 256 bytes): " +
                      resp.body.substr(0, resp.body.size() > 256 ? 256 : resp.body.size()));
        setApiError(outError, outInfo, err, ErrorCategory::Parse);
        return false;
    }

    outPage.games = std::move(parsed.games);
    outPage.offset = offset;
    outPage.limit = limit;
    outPage.total = parsed.total;
    outPage.totalKnown = parsed.totalKnown;
    if (parsed.totalKnown) {
        outPage.hasMore = (offset + outPage.games.size()) < parsed.total;
    } else {
        outPage.hasMore = outPage.games.size() >= limit;
    }

    logLine("API: fetched games page offset=" + std::to_string(offset) + " limit=" + std::to_string(limit) +
            " count=" + std::to_string(outPage.games.size()) + " platform=" + platformId);
    outError.clear();
    return true;
}

bool searchGamesRemote(const Config& cfg, const std::string& platformId, const std::string& query, size_t limit,
                       std::vector<Game>& outGames, std::string& outError, ErrorInfo* outInfo) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    outGames.clear();
    if (platformId.empty()) {
        setApiError(outError, outInfo, "Missing platform id for remote search.", ErrorCategory::Data);
        return false;
    }
    if (query.empty()) {
        outError.clear();
        return true;
    }
    if (limit == 0) {
        limit = kDefaultRemoteSearchLimit;
    }

    std::string encodedPid = romm::util::urlEncode(platformId);
    std::string encodedQ = romm::util::urlEncode(query);
    std::ostringstream url;
    url << cfg.serverUrl << "/api/search/roms?q=" << encodedQ << "&query=" << encodedQ << "&platform_ids=" << encodedPid
        << "&platform_id=" << encodedPid << "&limit=" << limit << "&offset=0";

    HttpResponse resp;
    std::string err;
    if (!httpGetJsonWithRetry(url.str(), authorizationHeader(cfg), cfg.httpTimeoutSeconds, resp, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }

    ParsedGamesPayload parsed;
    if (!parseGamesPayload(resp.body, platformId, cfg.serverUrl, parsed, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Parse);
        return false;
    }
    outGames = std::move(parsed.games);
    outError.clear();
    logLine("API: remote search query=\"" + query + "\" results=" + std::to_string(outGames.size()));
    return true;
}

bool enrichGameWithFiles(const Config& cfg, Game& g, std::string& outError, ErrorInfo* outInfo,
                         std::atomic<bool>* cancel) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    if (g.id.empty()) {
        setApiError(outError, outInfo, "Game missing id; cannot fetch files.", ErrorCategory::Data);
        return false;
    }

    const std::string auth = authorizationHeader(cfg);

    HttpResponse resp;
    std::string err;
    std::string url = cfg.serverUrl + "/api/roms/" + g.id;

    if (!httpGetJsonWithRetry(url, auth, cfg.httpTimeoutSeconds, resp, err, cancel)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }

    return parseDetailedRom(cfg, resp.body, g, outError, outInfo);
}

bool fetchBinary(const Config& cfg, const std::string& url, std::string& outData, std::string& outError,
                 ErrorInfo* outInfo) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    const std::string auth = authorizationForUrl(cfg, url);
    HttpResponse resp;
    std::string err;
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Accept", "*/*");
    if (!auth.empty()) {
        headers.emplace_back("Authorization", auth);
    }
    if (!httpRequest("GET", url, headers, cfg.httpTimeoutSeconds, resp, err)) {
        setApiError(outError, outInfo, err, ErrorCategory::Network);
        return false;
    }
    if (resp.statusCode < 200 || resp.statusCode >= 300) {
        setApiError(outError, outInfo,
                    "HTTP " + std::to_string(resp.statusCode) +
                        (resp.statusText.empty() ? "" : (" " + resp.statusText)),
                    ErrorCategory::Http);
        return false;
    }
    outData.swap(resp.body);
    return true;
}

} // namespace romm
