#include "romm/server_url.hpp"
#include <cctype>

namespace romm {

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

bool normalizeServerUrl(const std::string& input, std::string& normalized) {
    std::string url = input;
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back()))) {
        url.pop_back();
    }
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) {
        url.erase(url.begin());
    }
    if (url.find("://") == std::string::npos) {
        url = "https://" + url;
    }
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    std::string host, port, path, err;
    if (!parseHttpUrl(url, host, port, path, err) || host.empty() ||
        url.find_first_of("?#@\r\n\t ") != std::string::npos) {
        return false;
    }
    normalized = url;
    return true;
}
} // namespace romm
