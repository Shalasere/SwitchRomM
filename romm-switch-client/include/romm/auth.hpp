#pragma once

#include "romm/config.hpp"
#include "romm/server_url.hpp"
#include "romm/util.hpp"
#include <algorithm>
#include <cctype>

namespace romm {

// Return the complete Authorization value. Explicit tokens take precedence.
inline std::string authorizationHeader(const Config& cfg) {
    if (!cfg.apiToken.empty()) {
        return "Bearer " + cfg.apiToken;
    }
    if (cfg.username.empty() && cfg.password.empty()) {
        return {};
    }
    return "Basic " + util::base64Encode(cfg.username + ":" + cfg.password);
}

// Server-provided file/cover URLs and speed-test URLs can point to other hosts.
// Only send RomM credentials to the configured server's origin.
inline std::string authorizationForUrl(const Config& cfg, const std::string& url) {
    std::string serverHost, serverPort, serverPath, requestHost, requestPort, requestPath, err;
    if (!parseHttpUrl(cfg.serverUrl, serverHost, serverPort, serverPath, err) ||
        !parseHttpUrl(url, requestHost, requestPort, requestPath, err)) {
        return {};
    }
    const auto serverScheme = cfg.serverUrl.substr(0, cfg.serverUrl.find(":"));
    const auto requestScheme = url.substr(0, url.find(":"));
    if (util::toLowerAscii(serverHost) != util::toLowerAscii(requestHost) || serverPort != requestPort ||
        serverScheme != requestScheme) {
        return {};
    }
    return authorizationHeader(cfg);
}

} // namespace romm
