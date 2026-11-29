#include "romm/app/updater_flow.hpp"

#include "romm/app/app.hpp"
#include "romm/filesystem.hpp"
#include "romm/http_common.hpp"
#include "romm/logger.hpp"
#include "romm/self_update.hpp"
#include "romm/version.hpp"

#include <switch.h>

#include <cstdio>
#include <filesystem>
#include <utility>
#include <vector>

namespace romm {

namespace {

constexpr int kDefaultTimeoutSec = 20;
constexpr size_t kMaxReleaseJsonBytes = 2 * 1024 * 1024;
constexpr size_t kDiagnosticPrefixBytes = 64;

int requestTimeoutSec(const Config& config) {
    return config.httpTimeoutSeconds > 0 ? config.httpTimeoutSeconds : kDefaultTimeoutSec;
}

ErrorInfo httpStatusError(int statusCode, const std::string& detail, const char* userMessage) {
    ErrorInfo info;
    info.category = ErrorCategory::Network;
    info.code = ErrorCode::HttpStatus;
    info.httpStatus = statusCode;
    info.retryable = false;
    info.userMessage = userMessage;
    info.detail = detail;
    return info;
}

UpdateCheckResult checkLatestRelease(const UpdateCheckRequest& req) {
    UpdateCheckResult out;
    out.generation = req.generation;
    std::string err;
    HttpRequestOptions opt;
    opt.timeoutSec = requestTimeoutSec(req.config);
    opt.keepAlive = true;
    opt.decodeChunked = true;
    opt.maxBodyBytes = kMaxReleaseJsonBytes;
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"User-Agent", "romm-switch-client"},
        {"Accept", "application/vnd.github+json"},
    };

    HttpTransaction tx;
    if (!httpRequestBuffered("GET", kUpdateLatestReleaseUrl, headers, opt, tx, err)) {
        out.error = err;
        out.errorInfo = classifyError(err, ErrorCategory::Network);
        return out;
    }
    if (tx.parsed.statusCode != 200) {
        out.error = "GitHub latest release request failed (HTTP " + std::to_string(tx.parsed.statusCode) + ")";
        out.errorInfo = httpStatusError(tx.parsed.statusCode, out.error, "GitHub API request failed.");
        return out;
    }

    GitHubRelease release;
    if (!parseGitHubLatestReleaseJson(tx.body, release, err)) {
        out.error = err;
        out.errorInfo = classifyError(err, ErrorCategory::Data);
        return out;
    }
    GitHubAsset asset;
    if (!pickReleaseNroAsset(release, asset, err, kUpdateAssetName)) {
        out.release = release;
        out.error = err;
        out.errorInfo = classifyError(err, ErrorCategory::Data);
        return out;
    }

    out.ok = true;
    out.release = std::move(release);
    out.asset = std::move(asset);
    out.updateAvailable = compareVersions(out.release.tagName, appVersion()) > 0;
    return out;
}

std::string toHex(const unsigned char* bytes, size_t count, const char* digits, bool spaced) {
    std::string hex;
    hex.reserve(count * 3);
    for (size_t i = 0; i < count; ++i) {
        hex.push_back(digits[(bytes[i] >> 4) & 0xF]);
        hex.push_back(digits[bytes[i] & 0xF]);
        if (spaced && i + 1 < count) {
            hex.push_back(' ');
        }
    }
    return hex;
}

// The first bytes of a rejected download, as hex and printable ASCII, so an HTML or JSON error
// page served in place of the .nro is easy to recognise in the log.
std::string describeFilePrefix(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return std::string();
    }
    unsigned char buf[kDiagnosticPrefixBytes]{};
    const size_t count = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    if (count == 0) {
        return std::string();
    }
    std::string ascii;
    for (size_t i = 0; i < count; ++i) {
        ascii.push_back((buf[i] >= 32 && buf[i] < 127) ? static_cast<char>(buf[i]) : '.');
    }
    return " Prefix(hex): " + toHex(buf, count, "0123456789ABCDEF", true) + " Prefix(ascii): " + ascii;
}

// Keep a rejected download as <staged>.bad for inspection rather than deleting it.
std::string quarantineDownload(const std::string& tmpPath, const std::string& stagedPath) {
    const std::string badPath = stagedPath + ".bad";
    std::error_code ec;
    std::filesystem::remove(badPath, ec);
    ec.clear();
    std::filesystem::rename(tmpPath, badPath, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(tmpPath, ignored); // do not leave the temp file behind
    }
    return badPath;
}

void removeQuietly(const std::string& path) {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

UpdateDownloadResult downloadRelease(const UpdateDownloadRequest& req) {
    UpdateDownloadResult out;
    out.generation = req.generation;
    out.outPath = req.outPath;

    const std::string tmpPath = req.outPath + ".part";
    std::FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) {
        out.error = "Failed to open update temp file for write: " + tmpPath;
        out.errorInfo = classifyError(out.error, ErrorCategory::Filesystem);
        return out;
    }

    HttpRequestOptions opt;
    opt.timeoutSec = requestTimeoutSec(req.config);
    opt.keepAlive = false;
    opt.decodeChunked = true;
    opt.followRedirects = true; // GitHub serves release assets from a CDN via redirect
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"User-Agent", "romm-switch-client"},
        {"Accept", "application/octet-stream"},
    };

    uint64_t bytes = 0;
    Sha256Context sha;
    sha256ContextCreate(&sha);
    ParsedHttpResponse parsed;
    std::string err;
    const bool transferred = httpRequestStreamed(
        "GET", req.url, headers, opt, parsed,
        [&](const char* data, size_t n) -> bool {
            if (!data || n == 0) {
                return true;
            }
            if (std::fwrite(data, 1, n, f) != n) {
                return false;
            }
            sha256ContextUpdate(&sha, data, n);
            bytes += static_cast<uint64_t>(n);
            return true;
        },
        err);
    unsigned char digest[SHA256_HASH_SIZE];
    sha256ContextGetHash(&sha, digest);
    const std::string actualSha256 = toHex(digest, sizeof(digest), "0123456789abcdef", false);
    std::fclose(f);
    out.bytes = bytes;

    if (!transferred) {
        out.error = err.empty() ? "Update download failed." : err;
        out.errorInfo = classifyError(out.error, ErrorCategory::Network);
        removeQuietly(tmpPath);
        return out;
    }
    if (parsed.statusCode != 200) {
        out.error = "Update download failed (HTTP " + std::to_string(parsed.statusCode) + ")";
        out.errorInfo = httpStatusError(parsed.statusCode, out.error, "Download request failed.");
        removeQuietly(tmpPath);
        return out;
    }

    // The size comes from the release metadata. GitHub also publishes a SHA-256 per asset; when
    // present it must match exactly.
    const bool sizeMismatch = req.expectedSizeBytes > 0 && bytes != req.expectedSizeBytes;
    const bool hashMismatch = !req.expectedSha256.empty() && actualSha256 != req.expectedSha256;
    if (req.expectedSha256.empty()) {
        logLine("Update asset has no published SHA-256; checked size and NRO header only.");
    } else if (!hashMismatch) {
        logLine("Update SHA-256 verified: " + actualSha256);
    }

    if (!fileLooksLikeNro(tmpPath) || sizeMismatch || hashMismatch) {
        const std::string prefix = describeFilePrefix(tmpPath);
        const std::string badPath = quarantineDownload(tmpPath, req.outPath);
        if (sizeMismatch) {
            out.error = "Downloaded update size mismatch (got " + std::to_string(bytes) + ", expected " +
                        std::to_string(req.expectedSizeBytes) + ").";
        } else if (hashMismatch) {
            out.error = "Downloaded update failed its SHA-256 check (got " + actualSha256 + ", expected " +
                        req.expectedSha256 + "). It was not installed.";
        } else {
            out.error = "Downloaded file does not look like a valid NRO.";
        }
        out.error += prefix + " Saved as: " + badPath;
        if (!parsed.headersRaw.empty()) {
            logLine("Update download headers:\n" + parsed.headersRaw);
        }
        out.errorInfo = classifyError(out.error, ErrorCategory::Data);
        return out;
    }

    // Horizon's rename does not replace an existing file, so remove any earlier staged copy first.
    std::error_code ec;
    std::filesystem::remove(req.outPath, ec);
    ec.clear();
    std::filesystem::rename(tmpPath, req.outPath, ec);
    if (ec) {
        out.error = "Failed to finalize staged update: " + ec.message();
        out.errorInfo = classifyError(out.error, ErrorCategory::Filesystem);
        removeQuietly(tmpPath);
        return out;
    }

    if (!writeTextFileEnsureParent(kUpdatePendingPath, req.outPath)) {
        out.error = std::string("Failed to record pending update (") + kUpdatePendingPath + ")";
        out.errorInfo = classifyError(out.error, ErrorCategory::Filesystem);
        return out;
    }
    out.ok = true;
    return out;
}

} // namespace

void startUpdaterWorkers(Updater& updater) {
    updater.checkJobs.start(checkLatestRelease);
    updater.downloadJobs.start(downloadRelease);
}

void stopUpdaterWorkers(Updater& updater) {
    updater.checkJobs.stop();
    updater.downloadJobs.stop();
}

void initializeUpdaterStatus(App& app) {
    std::lock_guard<std::mutex> lock(app.status.mutex);
    app.status.updateStatus = "Press A to check for updates.";
}

void loadStagedUpdateState(App& app) {
    // Staged downloads live under the download cache to keep /switch tidy; only the pending
    // pointer sits in the app's own folder.
    const std::string updateDir = computeUpdateDirFromDownloadDir(app.config.downloadDir);
    ensureDirectory(updateDir);
    std::string pending;
    const bool pendingRecorded = readTextFileTrim(kUpdatePendingPath, pending) && !pending.empty();
    const std::string stagedPath = pendingRecorded ? pending : defaultStagedUpdatePath(updateDir);
    const bool stagedExists = fileExists(stagedPath);

    Status& status = app.status;
    std::lock_guard<std::mutex> lock(status.mutex);
    status.updateStagedPath = stagedPath;
    status.updateDownloaded = pendingRecorded || stagedExists;
    if (status.updateDownloaded) {
        status.updateStatus = "Update staged; restart app to apply.";
        if (status.updateAssetName.empty()) {
            status.updateAssetName = kUpdateAssetName;
        }
    }
}

void requestUpdateCheck(App& app) {
    UpdateCheckRequest req{};
    req.config = app.session.snapshot();
    {
        Status& status = app.status;
        std::lock_guard<std::mutex> lock(status.mutex);
        req.generation = ++app.updater.generation;
        app.updater.latestCheck = req.generation;
        status.updateCheckInFlight = true;
        status.updateChecked = false;
        status.updateAvailable = false;
        status.updateError.clear();
        status.updateStatus = "Checking GitHub releases...";
    }
    app.updater.checkJobs.submit(req);
}

void requestUpdateDownload(App& app) {
    UpdateDownloadRequest req{};
    req.config = app.session.snapshot();
    const std::string updateDir = computeUpdateDirFromDownloadDir(app.config.downloadDir);
    ensureDirectory(updateDir);
    {
        Status& status = app.status;
        std::lock_guard<std::mutex> lock(status.mutex);
        if (!status.updateAvailable || status.updateAssetUrl.empty()) {
            status.updateStatus = "No update available to download.";
            return;
        }
        if (status.updateDownloadInFlight) {
            status.updateStatus = "Update download already in progress.";
            return;
        }
        req.generation = ++app.updater.generation;
        app.updater.latestDownload = req.generation;
        req.url = status.updateAssetUrl;
        // Always stage to the cache location, never to a path left over in the pending pointer.
        req.outPath = defaultStagedUpdatePath(updateDir);
        req.expectedSizeBytes = status.updateAssetSizeBytes;
        req.expectedSha256 = status.updateAssetSha256;
        status.updateStagedPath = req.outPath;
        status.updateDownloadInFlight = true;
        status.updateDownloaded = false;
        status.updateError.clear();
        status.updateStatus = "Downloading update...";
    }
    app.updater.downloadJobs.submit(req);
}

void pollUpdater(App& app) {
    Status& status = app.status;
    if (auto check = app.updater.checkJobs.pollResult()) {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (check->generation == app.updater.latestCheck) {
            status.updateCheckInFlight = false;
            status.updateChecked = check->ok;
            status.updateError.clear();
            status.updateStatus.clear();
            if (!check->ok) {
                status.updateError = check->error.empty() ? "Update check failed." : check->error;
                status.updateStatus = "Press A to retry.";
            } else {
                status.updateLatestTag = check->release.tagName;
                status.updateLatestName = check->release.name;
                status.updateLatestPublishedAt = check->release.publishedAt;
                status.updateReleaseHtmlUrl = check->release.htmlUrl;
                status.updateAssetName = check->asset.name;
                status.updateAssetUrl = check->asset.downloadUrl;
                status.updateAssetSizeBytes = check->asset.sizeBytes;
                status.updateAssetSha256 = check->asset.sha256;
                status.updateAvailable = check->updateAvailable;
                status.updateStatus = check->updateAvailable ? "Update available." : "Up to date.";
            }
        }
    }
    if (auto download = app.updater.downloadJobs.pollResult()) {
        std::lock_guard<std::mutex> lock(status.mutex);
        if (download->generation == app.updater.latestDownload) {
            status.updateDownloadInFlight = false;
            status.updateError.clear();
            if (!download->ok) {
                status.updateDownloaded = false;
                status.updateError = download->error.empty() ? "Update download failed." : download->error;
                status.updateStatus = "Download failed. Press X to retry.";
            } else {
                status.updateDownloaded = true;
                status.updateStatus = "Download complete. Restart app to apply.";
            }
        }
    }
}

} // namespace romm
