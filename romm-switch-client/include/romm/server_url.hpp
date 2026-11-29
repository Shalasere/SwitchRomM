#pragma once
#include <string>

namespace romm {

// Split an http:// or https:// URL into host, port (the scheme's default when absent) and path
// (at least "/", query included).
bool parseHttpUrl(const std::string& url, std::string& host, std::string& portStr, std::string& path, std::string& err);

// Trim, default to https://, and drop a trailing slash; false for anything that is not a usable
// RomM server URL.
bool normalizeServerUrl(const std::string& input, std::string& normalized);

} // namespace romm
