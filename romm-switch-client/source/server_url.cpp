#include "romm/server_url.hpp"
#include "romm/api.hpp"
#include <cctype>

namespace romm {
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
