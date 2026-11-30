#pragma once
#include "romm/http_common.hpp"
#include "romm/device_credential.hpp"
#include "romm/server_url.hpp"
#include <functional>
#include <memory>
#include <string>

namespace romm {
struct PairingRequest {
    enum class Kind { Begin, Poll, Exchange } kind{Kind::Begin};
    uint64_t generation{0};
    std::string serverUrl, clientIdentifier, code;
    std::shared_ptr<std::atomic<bool>> cancelled;
    bool saveAccess{false}; // also ask for the permissions save sync needs
};

struct PairingResult {
    enum class Kind { Initialized, Pending, SlowDown, Authorized, Denied, Expired, Retry, Failed } kind{Kind::Failed};
    uint64_t generation{0};
    std::string deviceCode, userCode, verificationUrl, verificationUrlComplete, message;
    uint64_t expiresIn{0}, interval{5};
    DeviceCredential credential;
};

using PairingTransport =
    std::function<bool(const std::string&, const std::string&, const std::vector<std::pair<std::string, std::string>>&,
                       const HttpRequestOptions&, HttpTransaction&, std::string&)>;
// No authentication header is sent on pairing endpoints. Server response bodies are never logged.
PairingResult requestPairing(const PairingRequest& request, const PairingTransport& transport = httpRequestBuffered);
} // namespace romm
