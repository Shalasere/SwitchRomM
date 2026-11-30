#include "romm/server_url.hpp"
#include <cstdio>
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

namespace {

// Percent-encode characters that are not safe in a URL, keeping its structure ('/', ':', '?',
// '&', '=') and anything already percent-encoded.
std::string encodeUrlPath(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == ' ') {
            out += "%20";
            continue;
        }
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':' || c == '?' ||
            c == '&' || c == '=' || c == '%') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out.append(buf);
        }
    }
    return out;
}

} // namespace

std::string absoluteServerUrl(const std::string& url, const std::string& serverUrl) {
    if (url.empty()) {
        return url;
    }
    if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
        return encodeUrlPath(url);
    }
    if (!serverUrl.empty() && url.front() == '/') {
        if (serverUrl.back() == '/') {
            return encodeUrlPath(serverUrl.substr(0, serverUrl.size() - 1) + url);
        }
        return encodeUrlPath(serverUrl + url);
    }
    return encodeUrlPath(url);
}

} // namespace romm
