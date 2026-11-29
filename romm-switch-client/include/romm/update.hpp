#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace romm {

struct GitHubAsset {
    std::string name;
    std::string downloadUrl; // browser_download_url
    uint64_t sizeBytes{0};
    std::string sha256; // lowercase hex from GitHub's "digest" ("sha256:<hex>"); empty if not published
};

struct GitHubRelease {
    std::string tagName;     // e.g. "v0.2.7"
    std::string name;        // release title
    std::string body;        // release notes (may be large)
    std::string htmlUrl;     // release page
    std::string publishedAt; // ISO timestamp
    std::vector<GitHubAsset> assets;
};

// Parse GitHub release JSON (as returned by /repos/:owner/:repo/releases/latest).
bool parseGitHubLatestReleaseJson(const std::string& json, GitHubRelease& out, std::string& outError);

// Parse a GitHub asset digest ("sha256:<64 hex>") into lowercase hex; empty if absent or not SHA-256.
std::string sha256FromGitHubDigest(const std::string& digest);

// Normalize "v0.2.7" -> "0.2.7" (and trim).
std::string normalizeVersionTag(const std::string& tagOrVersion);

// Returns:
// -1 if a < b
//  0 if a == b
//  1 if a > b
// Comparison is numeric across dot-separated integer components. Non-numeric suffixes are ignored.
int compareVersions(const std::string& a, const std::string& b);

// A release asset link on github.com over https (GitHub then redirects to its CDN).
bool isGitHubReleaseAssetUrl(const std::string& url);

// Find the release's .nro asset: the exact preferredName when given, otherwise the first *.nro.
bool pickReleaseNroAsset(const GitHubRelease& rel, GitHubAsset& out, std::string& outError,
                         const std::string& preferredName = "romm-switch-client.nro");

} // namespace romm
