#pragma once
#include <string>

namespace romm {

// Split an http:// or https:// URL into host, port (the scheme's default when absent) and path
// (at least "/", query included).
bool parseHttpUrl(const std::string& url, std::string& host, std::string& portStr, std::string& path, std::string& err);

// Trim, default to https://, and drop a trailing slash; false for anything that is not a usable
// RomM server URL.
bool normalizeServerUrl(const std::string& input, std::string& normalized);

// RomM gives server-relative paths ("/assets/..."); make one absolute against `serverUrl` and
// percent-encode what is not URL-safe, keeping its structure and existing %-escapes.
std::string absoluteServerUrl(const std::string& url, const std::string& serverUrl);
} // namespace romm
