#pragma once

// The HTTP side of a download: a preflight that learns the file's size and whether the server
// resumes with Range requests, and a streaming GET that writes into temp part files.

#include "romm/config.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace romm {

struct PreflightInfo {
    bool supportsRanges{false};
    uint64_t contentLength{0};
    // Identifies this version of the file (a strong ETag, else Last-Modified); empty if the
    // server sends neither. Partial downloads are resumed only while it is unchanged.
    std::string validator;
    std::string error;
    int httpStatus{0}; // the probe's status code when it failed with an HTTP error
};

// HEAD first; if that fails or gives no size, a "Range: bytes=0-0" GET. Returns false (with
// info.error set) when the size cannot be learned.
bool preflight(const std::string& url, const std::string& authorization, int timeoutSec, std::atomic<bool>& stop,
               PreflightInfo& info);

struct StreamRequest {
    std::string url;
    std::string authorization;
    bool useRange{false};    // resume from startOffset with a Range request
    uint64_t startOffset{0}; // bytes already in the part files
    uint64_t totalSize{0};
    uint64_t partSize{0};
    std::string tmpDir;
};

// Where a streaming download reports the bytes it writes and the speed it measures.
class TransferSink {
public:
    virtual ~TransferSink() = default;
    virtual void addBytes(uint64_t bytes) = 0;
    virtual void setSpeed(double mbps) = 0;
};

// Download the rest of the file into tmpDir's part files, reporting each write to `sink`. On
// failure `err` says why ("Stopped" when `stop` was set) and `httpStatus` holds the server's
// status code when it answered (0 otherwise).
bool streamDownload(const StreamRequest& req, TransferSink& sink, const Config& cfg, std::atomic<bool>& stop,
                    std::string& err, int& httpStatus);

// "HTTP status <code>", plus a hint the user can act on for common codes.
std::string httpErrorMessage(int code);

} // namespace romm
