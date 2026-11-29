#include "romm/download_transfer.hpp"

#include "romm/download_storage.hpp"
#include "romm/http_common.hpp"
#include "romm/logger.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

namespace romm {

namespace {

constexpr size_t kStreamBufferBytes = 256 * 1024;
constexpr int kDefaultStreamTimeoutSec = 10;
constexpr int kMaxStreamTimeoutSec = 30;
constexpr uint64_t kThroughputProbeBytes = 10ULL * 1024ULL * 1024ULL; // first estimate after 10 MB
constexpr uint64_t kHeartbeatBytes = 100ULL * 1024ULL * 1024ULL;      // log progress every ~100 MB...
constexpr auto kHeartbeatInterval = std::chrono::seconds(10);         // ...or every 10 s

constexpr double kBytesPerMiB = 1024.0 * 1024.0;

// Writes a byte stream into consecutive part files ("00.part", "01.part", ...), keeping one
// open at a time and re-checking free space whenever a new part starts.
class PartWriter {
public:
    explicit PartWriter(const StreamRequest& req) : req_(req) {}

    ~PartWriter() { close(); }

    PartWriter(const PartWriter&) = delete;
    PartWriter& operator=(const PartWriter&) = delete;

    // Write `len` bytes at stream position `offset`, advancing it. `expectedBody` is how many
    // bytes this transfer should deliver in total, for the free-space check.
    bool write(uint64_t& offset, const char* data, size_t len, uint64_t expectedBody, std::string& err) {
        size_t written = 0;
        while (written < len) {
            const uint64_t partIdx = offset / req_.partSize;
            const uint64_t partOff = offset % req_.partSize;
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(req_.partSize - partOff, len - written));
            if (currentPart_ != static_cast<int>(partIdx) && !openPart(offset, partIdx, partOff, expectedBody, err)) {
                return false;
            }
            if (fwrite(data + written, 1, chunk, file_) != chunk) {
                err = "Write failed";
                close();
                return false;
            }
            offset += chunk;
            written += chunk;
        }
        return true;
    }

    // Close the open part. fclose flushes the large stdio buffer, so its result reports real
    // write failures.
    bool close() {
        bool flushed = true;
        if (file_) {
            flushed = fclose(file_) == 0;
            file_ = nullptr;
            currentPart_ = -1;
        }
        return flushed;
    }

private:
    bool openPart(uint64_t offset, uint64_t partIdx, uint64_t partOff, uint64_t expectedBody, std::string& err) {
        const uint64_t received = (offset >= req_.startOffset) ? (offset - req_.startOffset) : 0;
        const uint64_t remainingBytes = (expectedBody > received) ? (expectedBody - received) : 0;
        uint64_t freeBytes = 0;
        if (!ensureFreeSpace(req_.tmpDir, remainingBytes, &freeBytes)) {
            err = "Not enough free space (need " + std::to_string(remainingBytes) + " bytes + margin, have " +
                  std::to_string(freeBytes) + ")";
            logLine("Free-space recheck failed in stream: " + err);
            close();
            return false;
        }
        if (!close()) {
            err = "Write failed (flush)";
            logLine("Flush failed while switching part files");
            return false;
        }
        const std::string partPath = partFilePath(req_.tmpDir, static_cast<int>(partIdx));
        file_ = fopen(partPath.c_str(), "r+b");
        if (!file_) {
            file_ = fopen(partPath.c_str(), "w+b");
        }
        if (!file_) {
            err = "Open part failed";
            logLine("Open part failed: " + partPath);
            return false;
        }
        // A large stdio buffer cuts the number of SD card writes.
        static thread_local char ioBuf[kStreamBufferBytes];
        setvbuf(file_, ioBuf, _IOFBF, sizeof(ioBuf));
        if (fseek(file_, static_cast<long>(partOff), SEEK_SET) != 0) {
            err = "Seek failed";
            logLine("Seek failed in part " + partPath + " offset=" + std::to_string(partOff));
            close();
            return false;
        }
        currentPart_ = static_cast<int>(partIdx);
        return true;
    }

    const StreamRequest& req_;
    FILE* file_{nullptr};
    int currentPart_{-1};
};

// Check the response before writing anything: right status for a fresh or resumed download, no
// chunked encoding, and a body at least as long as expected. May narrow `expectedBody` to what
// the server says it will send.
bool validateStreamHeaders(const ParsedHttpResponse& headers, const StreamRequest& req, uint64_t& expectedBody,
                           std::string& err) {
    const int statusCode = headers.statusCode;
    if (statusCode >= 300 && statusCode < 400) {
        err = "Redirect not supported (HTTP " + std::to_string(statusCode) +
              (headers.location.empty() ? "" : " to " + headers.location) + ")";
        return false;
    }
    if (statusCode >= 400) {
        err = httpErrorMessage(statusCode);
        return false;
    }
    if (req.useRange && statusCode != 206) {
        err = "Range not honored (status " + std::to_string(statusCode) + ")";
        return false;
    }
    if (!req.useRange && statusCode != 200) {
        err = "Unexpected HTTP status " + std::to_string(statusCode);
        return false;
    }
    if (headers.chunked) {
        err = "Chunked transfer not supported for streaming downloads";
        return false;
    }
    if (headers.hasContentRange) {
        if (headers.contentRangeStart != req.startOffset) {
            err = "Content-Range start mismatch";
            return false;
        }
        expectedBody = (headers.contentRangeEnd - headers.contentRangeStart) + 1;
    } else if (!req.useRange && headers.hasContentLength && headers.contentLength > 0) {
        expectedBody = headers.contentLength;
    }
    if (headers.hasContentLength && expectedBody && headers.contentLength < expectedBody) {
        err = "Short body (Content-Length " + std::to_string(headers.contentLength) + " < expected " +
              std::to_string(expectedBody) + ")";
        return false;
    }
    // The response must carry the rest of the file. A shorter one (a truncated 200, or a 206 that
    // stops early) would otherwise be finalized as the complete file.
    if (req.totalSize > 0) {
        const uint64_t remaining = req.totalSize - std::min(req.startOffset, req.totalSize);
        const bool rangeEndsShort =
            headers.hasContentRange && (headers.contentRangeEnd + 1 != req.totalSize ||
                                        (headers.hasContentRangeTotal && headers.contentRangeTotal != req.totalSize));
        if (rangeEndsShort || (expectedBody && expectedBody != remaining)) {
            err = "Server sent " + std::to_string(expectedBody) + " bytes; expected " + std::to_string(remaining) +
                  " to complete the file";
            return false;
        }
    }
    logLine("Stream headers ok: status=" + std::to_string(statusCode) +
            " clen=" + std::to_string(headers.contentLength) + " expected=" + std::to_string(expectedBody) +
            (req.useRange ? " (range)" : ""));
    return true;
}

// Speed shown in the header, and periodic progress lines in the debug log.
class TransferProgress {
public:
    explicit TransferProgress(Status& status)
        : status_(status), start_(std::chrono::steady_clock::now()), lastBeat_(start_) {}

    void add(uint64_t bytes, uint64_t receivedSoFar) {
        bytesSinceBeat_ += bytes;
        if (!probeLogged_ && receivedSoFar >= kThroughputProbeBytes) {
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
            if (secs <= 0.0) {
                secs = 1e-6;
            }
            const double mbps = (receivedSoFar / kBytesPerMiB) / secs;
            logLine("Throughput estimate ~" + std::to_string(mbps) + " MB/s (first 10MB)");
            setSpeed(mbps);
            probeLogged_ = true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (bytesSinceBeat_ < kHeartbeatBytes && now - lastBeat_ <= kHeartbeatInterval) {
            return;
        }
        const double beatSecs = std::chrono::duration<double>(now - lastBeat_).count();
        if (beatSecs > 0.0) {
            setSpeed((bytesSinceBeat_ / kBytesPerMiB) / beatSecs);
        }
        std::string title;
        {
            std::lock_guard<std::mutex> lock(status_.mutex);
            title = status_.currentDownloadTitle;
        }
        logDebug("Heartbeat: " + title + " cur=" + std::to_string(status_.currentDownloadedBytes.load()) + "/" +
                     std::to_string(status_.currentDownloadSize.load()) +
                     " total=" + std::to_string(status_.totalDownloadedBytes.load()) + "/" +
                     std::to_string(status_.totalDownloadBytes.load()),
                 "DL");
        lastBeat_ = now;
        bytesSinceBeat_ = 0;
    }

    void logSummary(uint64_t received) const {
        const double secs =
            std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count());
        char summary[128];
        const double mib = received / kBytesPerMiB;
        if (mib >= 1.0) {
            std::snprintf(summary, sizeof(summary), "%.1f MiB in %.1f s (%.2f MiB/s)", mib, secs, mib / secs);
        } else {
            std::snprintf(summary, sizeof(summary), "%.1f KiB in %.1f s (%.2f MiB/s)", received / 1024.0, secs,
                          mib / secs);
        }
        logLine(std::string("Transfer finished: ") + summary);
    }

private:
    void setSpeed(double mbps) {
        std::lock_guard<std::mutex> lock(status_.mutex);
        status_.lastSpeedMBps = mbps;
    }

    Status& status_;
    std::chrono::steady_clock::time_point start_;
    std::chrono::steady_clock::time_point lastBeat_;
    uint64_t bytesSinceBeat_{0};
    bool probeLogged_{false};
};

} // namespace

// One wording for HTTP failures in preflight and streaming, with a hint the user can act on.
// Always starts with "HTTP status <code>" so callers can recognise specific statuses.
std::string httpErrorMessage(int code) {
    std::string msg = "HTTP status " + std::to_string(code);
    if (code == 401) {
        msg += ": authentication failed; check API_TOKEN or username/password";
    } else if (code == 403) {
        msg += ": access denied; check account permissions and token scopes";
    } else if (code == 404) {
        msg += ": file not found on the server; rescan the library in RomM";
    } else if (code == 416) {
        msg += ": requested byte range is not available";
    } else if (code >= 500) {
        msg += ": server error; try again later";
    }
    return msg;
}

bool isHttpStatusError(const std::string& err, int code) {
    return err.rfind("HTTP status " + std::to_string(code), 0) == 0;
}

// A strong ETag identifies the exact bytes; a weak one ("W/...") does not, so fall back to
constexpr size_t kMaxPreflightBodyBytes = 64 * 1024;

// Last-Modified. Empty when the server sends neither.
static std::string fileValidator(const ParsedHttpResponse& parsed) {
    if (!parsed.etag.empty() && parsed.etag.rfind("W/", 0) != 0) {
        return "etag:" + parsed.etag;
    }
    return parsed.lastModified.empty() ? std::string() : "modified:" + parsed.lastModified;
}

bool preflight(const std::string& url, const std::string& authorization, int timeoutSec, std::atomic<bool>& stop,
               PreflightInfo& info) {
    info = {};
    std::string lastBody; // start of the last response body, for error diagnosis
    auto doRequest = [&](const std::string& method, bool addRange00, int& outCode,
                         ParsedHttpResponse& outParsed) -> bool {
        outCode = 0;
        outParsed = ParsedHttpResponse{};
        std::vector<std::pair<std::string, std::string>> headers;
        if (!authorization.empty()) {
            headers.emplace_back("Authorization", authorization);
        }
        if (addRange00) {
            headers.emplace_back("Range", "bytes=0-0");
        }

        HttpRequestOptions opts;
        opts.timeoutSec = timeoutSec;
        opts.keepAlive = false;
        opts.decodeChunked = true;
        opts.cancelRequested = &stop;
        // The probe only needs headers (and one byte); a server ignoring the Range must not be
        // able to make it buffer the whole file in memory.
        opts.maxBodyBytes = kMaxPreflightBodyBytes;
        opts.stopAtMaxBody = true;

        HttpTransaction tx;
        std::string reqErr;
        if (!httpRequestBuffered(method, url, headers, opts, tx, reqErr)) {
            info.error = "Preflight network error: " + reqErr;
            return false;
        }
        outParsed = tx.parsed;
        outCode = outParsed.statusCode;
        lastBody = tx.body.substr(0, 160);
        if (outCode >= 300 && outCode < 400 && !outParsed.location.empty()) {
            logLine("Redirect not supported (" + std::to_string(outCode) + ") to " + outParsed.location);
        }
        return true;
    };

    int code = 0;
    ParsedHttpResponse parsed{};
    // Try HEAD
    if (doRequest("HEAD", false, code, parsed) && code >= 200 && code < 300) {
        info.contentLength = parsed.contentLength;
        info.supportsRanges = parsed.acceptRanges;
        info.validator = fileValidator(parsed);
        if (info.contentLength > 0) {
            return true;
        }
    }
    if (code != 0 && (code < 200 || code >= 300)) {
        logLine("Preflight HEAD returned HTTP " + std::to_string(code));
    }

    // Fallback: GET with Range 0-0
    if (!doRequest("GET", true, code, parsed)) {
        return false;
    }
    if (code == 206 || parsed.acceptRanges) {
        info.supportsRanges = true;
    }
    if (!(code == 200 || code == 206)) {
        logLine("Preflight Range GET returned HTTP " + std::to_string(code));
        if (!lastBody.empty()) {
            std::string snippet;
            for (char c : lastBody) {
                snippet += (c >= 32 && c < 127) ? c : ' ';
            }
            logLine("Preflight response body: " + snippet);
        }
        info.error = "Preflight " + httpErrorMessage(code);
        return false;
    }
    info.validator = fileValidator(parsed);
    uint64_t crTotal = parsed.hasContentRangeTotal ? parsed.contentRangeTotal : 0;
    if (crTotal > 0) {
        info.contentLength = crTotal;
    } else if (parsed.hasContentLength && parsed.contentLength > 0) {
        info.contentLength = parsed.contentLength;
    }
    if (info.contentLength == 0) {
        info.error = "Preflight response has no usable file size";
    }
    return info.contentLength > 0;
}

bool streamDownload(const StreamRequest& req, Status& status, const Config& cfg, std::atomic<bool>& stop,
                    std::string& err) {
    const int timeoutSec =
        std::min(cfg.httpTimeoutSeconds > 0 ? cfg.httpTimeoutSeconds : kDefaultStreamTimeoutSec, kMaxStreamTimeoutSec);
    uint64_t expectedBody = req.totalSize - req.startOffset;
    logLine("Stream start: url=" + req.url + " range=" + (req.useRange ? "true" : "false") +
            " start=" + std::to_string(req.startOffset) + " expect=" + std::to_string(expectedBody));

    PartWriter writer(req);
    TransferProgress progress(status);
    uint64_t offset = req.startOffset;
    ParsedHttpResponse headers{};
    bool headersValidated = false;
    auto checkHeaders = [&]() {
        if (!headersValidated) {
            headersValidated = validateStreamHeaders(headers, req, expectedBody, err);
        }
        return headersValidated;
    };

    std::vector<std::pair<std::string, std::string>> requestHeaders;
    if (!req.authorization.empty()) {
        requestHeaders.emplace_back("Authorization", req.authorization);
    }
    if (req.useRange && req.startOffset > 0) {
        requestHeaders.emplace_back("Range", "bytes=" + std::to_string(req.startOffset) + "-");
    }
    HttpRequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.keepAlive = false;
    opts.decodeChunked = false;
    opts.cancelRequested = &stop;

    std::string streamErr;
    bool ok = httpRequestStreamed(
        "GET", req.url, requestHeaders, opts, headers,
        [&](const char* data, size_t len) -> bool {
            if (!checkHeaders()) {
                return false;
            }
            const uint64_t receivedBefore = offset - req.startOffset;
            if (len == 0 || receivedBefore >= expectedBody) {
                return true; // ignore anything past the expected end
            }
            const size_t toUse = static_cast<size_t>(std::min<uint64_t>(len, expectedBody - receivedBefore));
            if (!writer.write(offset, data, toUse, expectedBody, err)) {
                return false;
            }
            status.currentDownloadedBytes.fetch_add(toUse);
            status.totalDownloadedBytes.fetch_add(toUse);
            progress.add(toUse, offset - req.startOffset);
            return true;
        },
        streamErr);

    if (!checkHeaders()) {
        writer.close();
        return false;
    }
    if (!writer.close() && ok) {
        ok = false;
        streamErr = "Write failed (flush)";
    }
    if (!ok) {
        if (streamErr == "Cancelled" || stop.load()) {
            err = "Stopped";
            return false;
        }
        if (err.empty()) {
            err = !streamErr.empty() && streamErr != "Sink aborted" ? streamErr : "Stream failed";
        }
        logLine("Stream recv error: " + err);
        return false;
    }

    const uint64_t received = offset - req.startOffset;
    if (stop.load()) {
        err = "Stopped";
        return false;
    }
    if (received < expectedBody) {
        err = "Short read";
        return false;
    }
    if (received > expectedBody) {
        err = "Overflow";
        return false;
    }
    progress.logSummary(received);
    return true;
}

} // namespace romm
