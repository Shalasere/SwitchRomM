#include "romm/http_common.hpp"

#include "romm/logger.hpp"
#include "romm/server_url.hpp"

#include <algorithm>
#include <cctype>
#include <mutex>

#include <curl/curl.h>

namespace romm {

namespace {

constexpr long kCurlBufferSize = 256L * 1024L;
constexpr long kMaxRedirects = 5;

bool isCancelled(const HttpRequestOptions& options) {
    return options.cancelRequested && options.cancelRequested->load(std::memory_order_acquire);
}

// Reject anything but http(s) URLs with a host before handing them to libcurl, which would
// otherwise accept other protocols.
bool validateHttpUrl(const std::string& url, std::string& err) {
    size_t schemeLen = 0;
    if (url.rfind("http://", 0) == 0) {
        schemeLen = 7;
    } else if (url.rfind("https://", 0) == 0) {
        schemeLen = 8;
    } else {
        err = "URL must start with http:// or https://";
        return false;
    }
    const std::string rest = url.substr(schemeLen);
    const std::string hostPort = rest.substr(0, rest.find('/'));
    if (hostPort.substr(0, hostPort.find(':')).empty()) {
        err = "Bad URL: missing host";
        return false;
    }
    return true;
}

// The transport failure as a typed error, from the curl result itself.
ErrorInfo transportError(CURLcode rc, bool cancelled, bool tooLarge, const std::string& detail) {
    if (cancelled) {
        return makeError(ErrorCategory::Network, ErrorCode::Cancelled, "Cancelled.", false, detail);
    }
    if (tooLarge) {
        return makeError(ErrorCategory::Data, ErrorCode::InvalidData, "The server's response was too large.", false,
                         detail);
    }
    switch (rc) {
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_RESOLVE_PROXY:
            return makeError(ErrorCategory::Network, ErrorCode::DnsFailure, "DNS lookup failed.", true, detail);
        case CURLE_COULDNT_CONNECT:
            return makeError(ErrorCategory::Network, ErrorCode::ConnectFailure, "Failed to connect to server.", true,
                             detail);
        case CURLE_OPERATION_TIMEDOUT:
            return makeError(ErrorCategory::Network, ErrorCode::Timeout, "Network operation timed out.", true, detail);
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_PEER_FAILED_VERIFICATION:
        case CURLE_SSL_CACERT_BADFILE:
        case CURLE_SSL_CERTPROBLEM:
            return makeError(ErrorCategory::Network, ErrorCode::TlsFailure,
                             "Secure connection failed (TLS). Check the server's certificate.", false, detail);
        default:
            return makeError(ErrorCategory::Network, ErrorCode::TransportFailure, "Network transport failed.", true,
                             detail);
    }
}

bool isNoBodyStatus(int statusCode) {
    return (statusCode >= 100 && statusCode < 200) || statusCode == 204 || statusCode == 304;
}

bool isHeadMethod(const std::string& method) {
    return method == "HEAD" || method == "head" || method == "Head";
}

struct CurlEasyHandle {
    CURL* handle{nullptr};
    bool owned{false};

    ~CurlEasyHandle() {
        if (owned && handle) {
            curl_easy_cleanup(handle);
        }
    }
};

// Use a wrapper so thread exit cleans up keep-alive handles (important for worker threads).
struct ThreadCurlKeepAliveEasy {
    CURL* handle{nullptr};

    ~ThreadCurlKeepAliveEasy() {
        if (handle) {
            curl_easy_cleanup(handle);
            handle = nullptr;
        }
    }
};

thread_local ThreadCurlKeepAliveEasy gCurlKeepAliveEasy;

static bool gCurlGlobalInitOk = false;
static bool gCurlGlobalCleaned = false;
static std::mutex gCurlGlobalMutex;

struct CurlHeaderState {
    std::string raw;
};

struct CurlProgressState {
    const HttpRequestOptions* options{nullptr};
    bool cancelled{false};
};

struct CurlBufferedWriteState {
    const HttpRequestOptions* options{nullptr};
    std::string* body{nullptr};
    bool sizeExceeded{false};
};

struct CurlStreamWriteState {
    const HttpRequestOptions* options{nullptr};
    const std::string* method{nullptr};
    const std::string* url{nullptr};
    bool upgradeRedirect{false}; // an http->https redirect to follow; its body is not passed on
    const std::function<bool(const char*, size_t)>* onData{nullptr};
    CurlHeaderState* headers{nullptr};
    ParsedHttpResponse* parsed{nullptr};
    bool headersParsed{false};
    bool parseFailed{false};
    bool sinkAborted{false};
    bool sizeExceeded{false};
    uint64_t streamed{0};
    std::string parseErr;
};

struct CurlSlist {
    curl_slist* head{nullptr};

    ~CurlSlist() {
        if (head) {
            curl_slist_free_all(head);
        }
    }
};

static bool ensureCurlGlobalInit(std::string& err) {
    // Several worker threads can make the first request at once; all must wait for one init.
    static std::once_flag once;
    static bool initOk = false;
    std::call_once(once, [] {
        initOk = (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
        gCurlGlobalInitOk = initOk;
    });
    if (!initOk) {
        err = "curl_global_init failed";
    }
    return initOk;
}

static bool acquireCurlHandle(bool keepAlive, CurlEasyHandle& out, std::string& err) {
    if (keepAlive) {
        if (!gCurlKeepAliveEasy.handle) {
            gCurlKeepAliveEasy.handle = curl_easy_init();
        }
        if (!gCurlKeepAliveEasy.handle) {
            err = "curl_easy_init failed";
            return false;
        }
        out.handle = gCurlKeepAliveEasy.handle;
        out.owned = false;
        curl_easy_reset(out.handle);
        return true;
    }
    out.handle = curl_easy_init();
    if (!out.handle) {
        err = "curl_easy_init failed";
        return false;
    }
    out.owned = true;
    return true;
}

static bool extractFinalHeaderBlock(const std::string& raw, std::string& out) {
    out.clear();
    size_t pos = 0;
    bool found = false;
    while (pos < raw.size()) {
        size_t end = raw.find("\r\n\r\n", pos);
        if (end == std::string::npos) {
            break;
        }
        std::string block = raw.substr(pos, end - pos);
        if (!block.empty() && block.rfind("HTTP/", 0) == 0) {
            out = std::move(block);
            found = true;
        }
        pos = end + 4;
    }
    if (found) {
        return true;
    }
    if (!raw.empty() && raw.rfind("HTTP/", 0) == 0) {
        out = raw;
        while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) {
            out.pop_back();
        }
        return true;
    }
    return false;
}

static bool parseCurlResponseHeaders(const CurlHeaderState& headerState, ParsedHttpResponse& out, std::string& err) {
    // After redirects or 100-continue, curl reports several header blocks; the last one counts.
    std::string block;
    if (!extractFinalHeaderBlock(headerState.raw, block)) {
        err = "Missing HTTP response headers";
        return false;
    }
    return parseHttpResponseHeaders(block, out, err);
}

static size_t curlHeaderCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* state = static_cast<CurlHeaderState*>(userdata);
    if (!state || !ptr) {
        return 0;
    }
    size_t n = size * nmemb;
    state->raw.append(ptr, n);
    return n;
}

static int curlProgressCallback(void* clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/, curl_off_t /*ultotal*/,
                                curl_off_t /*ulnow*/) {
    auto* state = static_cast<CurlProgressState*>(clientp);
    if (!state || !state->options) {
        return 0;
    }
    if (isCancelled(*state->options)) {
        state->cancelled = true;
        return 1;
    }
    return 0;
}

static size_t curlBufferedWriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* state = static_cast<CurlBufferedWriteState*>(userdata);
    if (!state || !state->body || !ptr) {
        return 0;
    }
    size_t n = size * nmemb;
    if (state->options && state->options->maxBodyBytes > 0 && state->body->size() + n > state->options->maxBodyBytes) {
        state->sizeExceeded = true;
        return 0;
    }
    state->body->append(ptr, n);
    return n;
}

static size_t curlStreamWriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* state = static_cast<CurlStreamWriteState*>(userdata);
    if (!state || !ptr) {
        return 0;
    }
    size_t n = size * nmemb;
    if (n == 0) {
        return 0;
    }

    if (!state->headersParsed) {
        std::string err;
        if (!parseCurlResponseHeaders(*state->headers, *state->parsed, err)) {
            state->parseFailed = true;
            state->parseErr = err;
            return 0;
        }
        state->headersParsed = true;
        std::string target;
        state->upgradeRedirect =
            httpsUpgradeTarget(*state->method, *state->url, state->parsed->statusCode, state->parsed->location, target);
    }
    if (state->upgradeRedirect) {
        return n; // the redirect's own body; the request is repeated over https
    }

    if (state->options && state->options->maxBodyBytes > 0 && state->streamed + n > state->options->maxBodyBytes) {
        state->sizeExceeded = true;
        return 0;
    }

    if (state->onData && !(*state->onData)(ptr, n)) {
        state->sinkAborted = true;
        return 0;
    }

    state->streamed += static_cast<uint64_t>(n);
    return n;
}

static bool setupCurlRequest(CURL* easy, const std::string& method, const std::string& url,
                             const std::vector<std::pair<std::string, std::string>>& headers,
                             const HttpRequestOptions& options, CurlHeaderState& headerState,
                             CurlProgressState& progressState, CurlSlist& reqHeaders, std::string& err) {
    if (curl_easy_setopt(easy, CURLOPT_URL, url.c_str()) != CURLE_OK) {
        err = "Failed to set request URL";
        return false;
    }
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, options.followRedirects ? 1L : 0L);
    if (options.followRedirects) {
        curl_easy_setopt(easy, CURLOPT_MAXREDIRS, kMaxRedirects);
        // Redirects may only go to https: a followed redirect must not downgrade the connection.
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
        curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    }
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(easy, CURLOPT_FAILONERROR, 0L);
    // Raise libcurl's transfer buffer to reduce callback churn on large downloads.
    curl_easy_setopt(easy, CURLOPT_BUFFERSIZE, kCurlBufferSize);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, options.timeoutSec > 0 ? options.timeoutSec : 0);
    // Match prior behavior: timeout means connect/idle timeout, not full-transfer cap.
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 0L);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_TIME, options.timeoutSec > 0 ? options.timeoutSec : 0);
    curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, options.keepAlive ? 0L : 1L);
    curl_easy_setopt(easy, CURLOPT_FRESH_CONNECT, options.keepAlive ? 0L : 1L);

    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, curlHeaderCallback);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, &headerState);

    progressState.options = &options;
    progressState.cancelled = false;
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, curlProgressCallback);
    curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &progressState);

    for (const auto& kv : headers) {
        reqHeaders.head = curl_slist_append(reqHeaders.head, (kv.first + ": " + kv.second).c_str());
    }
    if (reqHeaders.head) {
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, reqHeaders.head);
    }

    // Handles can be reused: clear the previous payload before setting method/body.
    curl_easy_setopt(easy, CURLOPT_POSTFIELDS, nullptr);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(0));
    curl_easy_setopt(easy, CURLOPT_NOBODY, 0L);
    curl_easy_setopt(easy, CURLOPT_HTTPGET, 0L);
    curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, nullptr);
    if (isHeadMethod(method)) {
        curl_easy_setopt(easy, CURLOPT_NOBODY, 1L);
        curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, "HEAD");
    } else if (method == "GET") {
        curl_easy_setopt(easy, CURLOPT_HTTPGET, 1L);
    } else {
        curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, method.c_str());
    }
    if (!options.requestBody.empty() || method == "POST" || method == "PUT" || method == "PATCH") {
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, options.requestBody.data());
        curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(options.requestBody.size()));
        curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, method.c_str());
    }
    return true;
}

} // namespace

static bool performBuffered(const std::string& method, const std::string& url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            const HttpRequestOptions& options, HttpTransaction& out, std::string& err) {
    out = HttpTransaction{};
    err.clear();
    if (!validateHttpUrl(url, err)) {
        return false;
    }

    if (!ensureCurlGlobalInit(err)) {
        return false;
    }
    CurlEasyHandle easy;
    if (!acquireCurlHandle(options.keepAlive, easy, err)) {
        return false;
    }

    CurlHeaderState headerState;
    CurlProgressState progressState;
    CurlSlist reqHeaders;
    if (!setupCurlRequest(easy.handle, method, url, headers, options, headerState, progressState, reqHeaders, err)) {
        return false;
    }

    CurlBufferedWriteState writeState;
    writeState.options = &options;
    writeState.body = &out.body;
    curl_easy_setopt(easy.handle, CURLOPT_WRITEFUNCTION, curlBufferedWriteCallback);
    curl_easy_setopt(easy.handle, CURLOPT_WRITEDATA, &writeState);

    CURLcode rc = curl_easy_perform(easy.handle);
    const bool stoppedAtLimit = rc == CURLE_WRITE_ERROR && writeState.sizeExceeded && options.stopAtMaxBody;
    if (rc != CURLE_OK && !stoppedAtLimit) {
        if (progressState.cancelled || isCancelled(options)) {
            err = "Cancelled";
        } else if (writeState.sizeExceeded) {
            err = "HTTP body exceeds configured max size";
        } else if (rc == CURLE_OPERATION_TIMEDOUT) {
            err = "Recv timed out";
        } else {
            err = std::string("CURL failed: ") + curl_easy_strerror(rc);
        }
        out.error = transportError(rc, progressState.cancelled || isCancelled(options), writeState.sizeExceeded, err);
        return false;
    }

    if (!parseCurlResponseHeaders(headerState, out.parsed, err)) {
        return false;
    }
    if (options.maxBodyBytes > 0 && out.body.size() > options.maxBodyBytes && !options.stopAtMaxBody) {
        err = "HTTP body exceeds configured max size";
        return false;
    }
    if (isHeadMethod(method) || isNoBodyStatus(out.parsed.statusCode)) {
        out.body.clear();
    }
    return true;
}

static bool performStreamed(const std::string& method, const std::string& url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            const HttpRequestOptions& options, ParsedHttpResponse& outHeaders,
                            const std::function<bool(const char*, size_t)>& onData, std::string& err,
                            ErrorInfo* outError, bool& upgradeRedirect) {
    upgradeRedirect = false;
    outHeaders = ParsedHttpResponse{};
    err.clear();
    if (!validateHttpUrl(url, err)) {
        return false;
    }

    if (!ensureCurlGlobalInit(err)) {
        return false;
    }
    CurlEasyHandle easy;
    if (!acquireCurlHandle(options.keepAlive, easy, err)) {
        return false;
    }

    CurlHeaderState headerState;
    CurlProgressState progressState;
    CurlSlist reqHeaders;
    if (!setupCurlRequest(easy.handle, method, url, headers, options, headerState, progressState, reqHeaders, err)) {
        return false;
    }

    CurlStreamWriteState writeState;
    writeState.options = &options;
    writeState.method = &method;
    writeState.url = &url;
    writeState.onData = &onData;
    writeState.headers = &headerState;
    writeState.parsed = &outHeaders;
    curl_easy_setopt(easy.handle, CURLOPT_WRITEFUNCTION, curlStreamWriteCallback);
    curl_easy_setopt(easy.handle, CURLOPT_WRITEDATA, &writeState);

    CURLcode rc = curl_easy_perform(easy.handle);
    if (writeState.upgradeRedirect) {
        upgradeRedirect = true;
        return true;
    }

    if (!writeState.headersParsed) {
        if (!parseCurlResponseHeaders(headerState, outHeaders, err)) {
            if (rc != CURLE_OK) {
                if (progressState.cancelled || isCancelled(options)) {
                    err = "Cancelled";
                } else {
                    err = std::string("CURL failed: ") + curl_easy_strerror(rc);
                }
                if (outError) {
                    *outError = transportError(rc, progressState.cancelled || isCancelled(options), false, err);
                }
            }
            return false;
        }
        writeState.headersParsed = true;
        std::string target;
        if (httpsUpgradeTarget(method, url, outHeaders.statusCode, outHeaders.location, target)) {
            upgradeRedirect = true;
            return true;
        }
    }

    if (rc != CURLE_OK) {
        if (progressState.cancelled || isCancelled(options)) {
            err = "Cancelled";
        } else if (writeState.sinkAborted) {
            err = "Sink aborted";
        } else if (writeState.sizeExceeded) {
            err = "HTTP body exceeds configured max size";
        } else if (writeState.parseFailed) {
            err = writeState.parseErr;
        } else if (rc == CURLE_OPERATION_TIMEDOUT) {
            err = "Recv timed out";
        } else {
            err = std::string("CURL failed: ") + curl_easy_strerror(rc);
        }
        if (outError) {
            *outError =
                transportError(rc, progressState.cancelled || isCancelled(options), writeState.sizeExceeded, err);
        }
        return false;
    }

    if (options.maxBodyBytes > 0 && writeState.streamed > options.maxBodyBytes) {
        err = "HTTP body exceeds configured max size";
        return false;
    }
    if (!(isHeadMethod(method) || isNoBodyStatus(outHeaders.statusCode)) && outHeaders.hasContentLength &&
        writeState.streamed < outHeaders.contentLength) {
        err = "Short read";
        return false;
    }
    return true;
}

bool httpsUpgradeTarget(const std::string& method, const std::string& url, int status, const std::string& location,
                        std::string& target) {
    const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    const bool repeatable = method == "GET" || method == "HEAD" || status == 307 || status == 308;
    if (!redirect || !repeatable || url.rfind("http://", 0) != 0 || location.rfind("https://", 0) != 0 ||
        location.find_first_of(" \t\r\n\\@") != std::string::npos) {
        return false;
    }
    std::string fromHost, fromPort, fromPath, toHost, toPort, toPath, err;
    if (!parseHttpUrl(url, fromHost, fromPort, fromPath, err) || !parseHttpUrl(location, toHost, toPort, toPath, err)) {
        return false;
    }
    auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    if (lower(fromHost) != lower(toHost) || toPort != "443") {
        return false;
    }
    target = location;
    return true;
}

namespace {
void logHttpsUpgrade(const std::string& url, const std::string& target) {
    logLine("Server redirected " + url + " to " + target +
            "; following it over https. Set the server URL to https:// to skip this redirect.");
}
} // namespace

bool httpRequestBuffered(const std::string& method, const std::string& url,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         const HttpRequestOptions& options, HttpTransaction& out, std::string& err) {
    if (!performBuffered(method, url, headers, options, out, err)) {
        return false;
    }
    std::string target;
    if (!httpsUpgradeTarget(method, url, out.parsed.statusCode, out.parsed.location, target)) {
        return true;
    }
    logHttpsUpgrade(url, target);
    return performBuffered(method, target, headers, options, out, err); // followed once, never again
}

bool httpRequestStreamed(const std::string& method, const std::string& url,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         const HttpRequestOptions& options, ParsedHttpResponse& outHeaders,
                         const std::function<bool(const char*, size_t)>& onData, std::string& err,
                         ErrorInfo* outError) {
    bool upgrade = false;
    if (!performStreamed(method, url, headers, options, outHeaders, onData, err, outError, upgrade)) {
        return false;
    }
    if (!upgrade) {
        return true;
    }
    const std::string target = outHeaders.location;
    logHttpsUpgrade(url, target);
    bool again = false;
    if (!performStreamed(method, target, headers, options, outHeaders, onData, err, outError, again)) {
        return false;
    }
    if (again) { // a second redirect is not followed
        err = "Too many redirects";
        return false;
    }
    return true;
}

bool httpInit(std::string& err) {
    return ensureCurlGlobalInit(err);
}

void httpShutdown() {
    // Note: thread-local keep-alive handles on worker threads are cleaned up by their TLS destructor.
    // Here we only do best-effort cleanup for the current thread + libcurl global cleanup.
    if (gCurlKeepAliveEasy.handle) {
        curl_easy_cleanup(gCurlKeepAliveEasy.handle);
        gCurlKeepAliveEasy.handle = nullptr;
    }
    std::lock_guard<std::mutex> lock(gCurlGlobalMutex);
    if (gCurlGlobalCleaned) {
        return;
    }
    if (gCurlGlobalInitOk) {
        curl_global_cleanup();
    }
    gCurlGlobalCleaned = true;
    gCurlGlobalInitOk = false;
}

} // namespace romm
