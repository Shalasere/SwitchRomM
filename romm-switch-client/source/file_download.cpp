#include "romm/file_download.hpp"

#include "romm/api.hpp"
#include "romm/auth.hpp"
#include "romm/download_storage.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/manifest.hpp"
#include "romm/network.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace romm {

namespace {

constexpr int kMaxRetryBackoffMs = 2000;
constexpr int kRetryBackoffStepMs = 500;
constexpr int kMaxStreamAttempts = 3;
// How long a download waits for Wi-Fi to come back (e.g. after sleep) before it counts as failed.
constexpr auto kReconnectWait = std::chrono::minutes(2);
// A preflight size below this (that also disagrees with RomM's metadata) is probably an error
// page rather than the file.
constexpr uint64_t kTinyContentThreshold = 1024ULL * 1024ULL;
// Temp folder names keep only the start of the title and ROM id, to stay well inside FAT32 limits.
constexpr size_t kTempTitleChars = 12;
constexpr size_t kTempIdChars = 8;

// If the connection is down, wait for it and say so on screen. Returns true when the network is up.
bool awaitConnection(DownloadReporter& reporter, std::atomic<bool>& stop) {
    if (internetConnected()) {
        return true;
    }
    logLine("No internet connection; waiting for Wi-Fi before continuing.");
    reporter.setWaitingForNetwork(true);
    const bool connected = waitForInternet(stop, kReconnectWait);
    reporter.setWaitingForNetwork(false);
    logLine(connected ? "Connection restored; continuing." : "Still no connection; giving up on this file.");
    return connected;
}

// Downloads one file of a bundle into temp part files, resuming whatever is already there, then
// moves it into the ROM's folder. On failure, error() says why.
class FileDownload {
public:
    FileDownload(Game game, const DownloadFileSpec* spec, DownloadReporter& reporter, const Config& cfg,
                 std::atomic<bool>& stop)
        : g_(std::move(game)), spec_(spec), reporter_(reporter), cfg_(cfg), stop_(stop) {}

    const std::string& error() const { return err_; }

    bool run() {
        auth_ = authorizationForUrl(cfg_, g_.downloadUrl);
        // Final outputs live under <downloadDir>/<platform>/<rom>/...
        baseDir_ = romFinalDir(cfg_, g_);
        ensureDirectory(baseDir_);
        idSuffix_ = safePathComponent(!g_.id.empty() ? g_.id : g_.fileId);
        if (idSuffix_.size() > kTempIdChars) {
            idSuffix_ = idSuffix_.substr(0, kTempIdChars);
        }
        finalPath_ = std::filesystem::path(baseDir_) / std::filesystem::path(outputRelativePath());
        ensureDirectory(finalPath_.parent_path().string());
        if (alreadyOnDisk()) {
            return true;
        }
        // Temps live under <downloadDir>/temp/<platform>/<romId>/<fileId>/...
        tempRoot_ = romTempDir(cfg_, g_) + "/" + safePathComponent(g_.fileId);
        ensureDirectory(tempRoot_);
        if (g_.downloadUrl.empty()) {
            logLine("No download URL for " + g_.title);
            return fail("No download URL");
        }
        tmpDir_ = tempRoot_ + "/" + tempFolderName();
        manifestPath_ = tmpDir_ + "/manifest.json";
        ensureDirectory(tmpDir_);
        logLine("Using temp dir: " + tmpDir_);
        logLine("Download URL: " + g_.downloadUrl);

        originalSize_ = g_.sizeBytes;
        if (!runPreflight()) {
            return false;
        }
        applyServerSize();
        partSize_ = partSizeFor(cfg_, totalSize_);
        prepareManifest();
        if (!resumeFromTempParts()) {
            return false;
        }
        if (!checkPlausibleSize()) {
            return false;
        }
        // Checked after the size check: a metadata refresh there clears the temp data.
        const bool alreadyComplete = haveAllBytes();
        if (!alreadyComplete && !transferWithRetries()) {
            if (err_.empty()) {
                err_ = "Download failed";
            }
            logLine("Download failed: " + err_);
            return false;
        }
        return moveIntoPlace();
    }

private:
    // Where the file goes inside the ROM's folder: the server's relative path, else its name.
    std::string outputRelativePath() const {
        std::string rel;
        if (spec_ && !spec_->relativePath.empty()) {
            rel = sanitizeRelativePath(spec_->relativePath);
        } else if (!g_.fsName.empty()) {
            rel = sanitizeRelativePath(g_.fsName);
        } else if (spec_) {
            rel = sanitizeRelativePath(spec_->name);
        } else {
            rel = sanitizeRelativePath(g_.title);
            if (rel.empty()) {
                rel = "rom";
            }
            if (!idSuffix_.empty()) {
                rel += "_" + idSuffix_;
            }
            rel += ".nsp";
        }
        if (rel.empty()) {
            rel = "rom_" + idSuffix_ + ".nsp";
        }
        return rel;
    }

    // "<short title>_<short id>.tmp"
    std::string tempFolderName() const {
        std::string name = safePathComponent(g_.title);
        if (name.empty() && !g_.fsName.empty()) {
            name = safePathComponent(g_.fsName);
        }
        if (name.size() > kTempTitleChars) {
            name = name.substr(0, kTempTitleChars);
        }
        if (name.empty()) {
            name = idSuffix_.empty() ? "rom" : idSuffix_;
        }
        if (!idSuffix_.empty()) {
            name += "_" + idSuffix_;
        }
        return name + ".tmp";
    }

    // A finished output with the expected size (a file, or a FAT32 split folder) is reused.
    bool alreadyOnDisk() {
        if (!spec_ || spec_->sizeBytes == 0 || outputSizeOnDisk(finalPath_) != spec_->sizeBytes) {
            return false;
        }
        logLine("Skipping existing complete file " + finalPath_.string());
        reporter_.setFileDone(spec_->sizeBytes);
        return true;
    }

    bool runPreflight() {
        awaitConnection(reporter_, stop_);
        if (preflight(g_.downloadUrl, auth_, cfg_.httpTimeoutSeconds, stop_, pf_)) {
            logLine("Preflight for " + g_.title + " len=" + std::to_string(pf_.contentLength) +
                    " ranges=" + (pf_.supportsRanges ? "true" : "false"));
            return true;
        }
        logLine("Preflight failed for " + g_.title + " (HEAD/Range probe). Aborting download.");
        if (!internetConnected()) {
            pf_.error = kNotConnectedMessage;
        }
        // Leave a manifest with the reason so the failure still shows after a restart.
        Manifest failed = buildManifestFor(g_, g_.sizeBytes, partSizeFor(cfg_, g_.sizeBytes));
        failed.failureReason = pf_.error;
        writeManifestFile(manifestPath_, failed);
        return fail(pf_.error);
    }

    // The server's size wins over RomM's metadata.
    void applyServerSize() {
        uint64_t effectiveSize = pf_.contentLength ? pf_.contentLength : g_.sizeBytes;
        if (pf_.contentLength != 0 && pf_.contentLength != g_.sizeBytes) {
            logLine("Warning: server size " + std::to_string(pf_.contentLength) + " differs from metadata " +
                    std::to_string(g_.sizeBytes));
        }
        g_.sizeBytes = effectiveSize;
        totalSize_ = effectiveSize;
        reporter_.setFileSize(effectiveSize);
    }

    // Reuse the temp manifest only if it still describes this file; otherwise start over.
    void prepareManifest() {
        bool needRewrite = true;
        if (readManifestFile(manifestPath_, manifest_)) {
            // Same size is not enough: a replaced file of equal size (a fixed dump, say) must not be
            // stitched onto the old bytes. Manifests from before validators were recorded have none.
            const bool sameVersion =
                manifest_.validator.empty() || pf_.validator.empty() || manifest_.validator == pf_.validator;
            const bool compatible = sameVersion && manifestCompatible(manifest_, g_, totalSize_, partSize_);
            if (compatible && manifest_.failureReason.empty() && manifest_.validator == pf_.validator) {
                needRewrite = false;
            } else if (!compatible) {
                // The server's file changed (size, part layout or IDs): old parts belong to different
                // bytes and must not be joined with new data.
                logLine("Temp data for " + g_.title + " no longer matches the server file; starting over");
                removeDirRecursive(tmpDir_);
                ensureDirectory(tmpDir_);
            }
        }
        if (needRewrite) {
            manifest_ = buildManifestFor(g_, totalSize_, partSize_);
            manifest_.validator = pf_.validator;
            writeManifestFile(manifestPath_, manifest_);
        }
    }

    // Count the temp parts that match the manifest, drop the rest, and report what is already
    // downloaded. Fails only if the SD card lacks room for the remainder.
    bool resumeFromTempParts() {
        const ResumePlan plan = planResume(manifest_, scanPartFiles(tmpDir_));
        logLine("Resume plan: valid=" + std::to_string(plan.validParts.size()) +
                " partial=" + std::to_string(plan.partialIndex) + " bytesHave=" + std::to_string(plan.bytesHave) +
                " bytesNeed=" + std::to_string(plan.bytesNeed));
        // Only the remaining bytes need room; finalizing renames in place.
        uint64_t freeBytes = 0;
        if (!ensureFreeSpace(baseDir_, plan.bytesNeed, &freeBytes)) {
            const std::string msg = "Not enough free space (need " + std::to_string(plan.bytesNeed) +
                                    " bytes + margin, have " + std::to_string(freeBytes) + ")";
            logLine(msg + " for " + g_.title);
            return fail(msg);
        }
        // Never append onto bad data.
        for (int idx : plan.invalidParts) {
            const std::string path = partFilePath(tmpDir_, idx);
            std::error_code ec;
            std::filesystem::remove(path, ec);
            if (ec) {
                logLine("Warning: failed to remove invalid part " + path + " err=" + ec.message());
            }
        }
        if (plan.partialIndex >= 0 && plan.partialBytes > 0) {
            logLine("Resuming partial part idx=" + std::to_string(plan.partialIndex) +
                    " bytes=" + std::to_string(plan.partialBytes));
        }
        if (!plan.validParts.empty()) {
            for (auto& part : manifest_.parts) {
                if (std::find(plan.validParts.begin(), plan.validParts.end(), part.index) != plan.validParts.end()) {
                    part.completed = true;
                }
            }
            writeManifestFile(manifestPath_, manifest_);
        }

        haveBytes_ = std::min<uint64_t>(plan.bytesHave, totalSize_);
        reporter_.setFileDone(haveBytes_);
        logLine("Resume state: haveBytes=" + std::to_string(haveBytes_) + " total=" + std::to_string(totalSize_) +
                " ranges=" + (pf_.supportsRanges ? "true" : "false"));
        return true;
    }

    // Ask RomM for the ROM's files again (once per file), e.g. after a 404 from a stale URL, and
    // start this file over from its fresh URL and size.
    bool refreshMetadata() {
        if (refreshedMetadata_) {
            return false;
        }
        refreshedMetadata_ = true;
        logLine("Refreshing metadata for " + g_.title + " after bad response");
        std::string enrichErr;
        if (!enrichGameWithFiles(cfg_, g_, enrichErr, nullptr, &stop_)) {
            logLine("Metadata refresh failed: " + enrichErr);
            err_ = enrichErr;
            return false;
        }
        if (spec_) {
            auto refreshed = std::find_if(g_.files.begin(), g_.files.end(),
                                          [&](const RomFile& file) { return file.id == spec_->fileId; });
            if (refreshed == g_.files.end()) {
                err_ = "Selected file disappeared during metadata refresh";
                return false;
            }
            g_.fileId = refreshed->id;
            g_.fsName = refreshed->name;
            g_.downloadUrl = refreshed->url;
            g_.sizeBytes = refreshed->sizeBytes;
        }
        auth_ = authorizationForUrl(cfg_, g_.downloadUrl);
        removeDirRecursive(tmpDir_);
        ensureDirectory(tmpDir_);
        haveBytes_ = 0;
        reporter_.setFileDone(0);
        if (!preflight(g_.downloadUrl, auth_, cfg_.httpTimeoutSeconds, stop_, pf_)) {
            logLine("Preflight after refresh failed");
            err_ = pf_.error;
            return false;
        }
        logLine("Refresh succeeded; new URL=" + g_.downloadUrl + " len=" + std::to_string(pf_.contentLength));
        totalSize_ = pf_.contentLength ? pf_.contentLength : g_.sizeBytes;
        g_.sizeBytes = totalSize_;
        reporter_.setFileSize(totalSize_);
        partSize_ = partSizeFor(cfg_, totalSize_);
        manifest_ = buildManifestFor(g_, totalSize_, partSize_);
        writeManifestFile(manifestPath_, manifest_);
        return true;
    }

    // Without Range support a partial file cannot be continued; drop it and start from zero.
    void restartWithoutRange() {
        logLine("Server does not support Range; restarting download for " + g_.title);
        removeDirRecursive(tmpDir_);
        ensureDirectory(tmpDir_);
        haveBytes_ = 0;
        reporter_.setFileDone(0);
    }

    // After a failed attempt, continue from what actually reached the SD card.
    void resyncWithDisk() {
        haveBytes_ = pf_.supportsRanges ? std::min<uint64_t>(partBytesOnDisk(tmpDir_), totalSize_) : 0;
        reporter_.setFileDone(haveBytes_);
    }

    // Every byte may already be in temp (e.g. finalize was interrupted): then go straight to
    // finalize, since requesting "bytes=<total>-" would only earn a 416 from the server.
    bool haveAllBytes() const {
        if (totalSize_ > 0 && haveBytes_ >= totalSize_) {
            logLine("All bytes already downloaded for " + g_.title + "; finalizing");
            return true;
        }
        return false;
    }

    // A tiny size that disagrees with RomM's metadata is probably an error page; refresh the
    // file's metadata once before trusting it.
    bool checkPlausibleSize() {
        if (pf_.contentLength == 0 || pf_.contentLength >= kTinyContentThreshold ||
            pf_.contentLength == originalSize_) {
            return true;
        }
        logLine("Tiny Content-Length (" + std::to_string(pf_.contentLength) + " bytes) for " + g_.title +
                "; attempting metadata refresh");
        if (!refreshMetadata()) {
            return fail("Server returned unexpected Content-Length (" + std::to_string(pf_.contentLength) + " bytes)");
        }
        return true;
    }

    // Up to three attempts. A lost connection waits for Wi-Fi without using an attempt; a 404
    // refreshes the URL once and starts the attempts again.
    bool transferWithRetries() {
        int attempt = 0;
        while (attempt < kMaxStreamAttempts && !stop_.load()) {
            if (!pf_.supportsRanges && haveBytes_ > 0) {
                restartWithoutRange();
            }
            const bool useRange = pf_.supportsRanges && haveBytes_ > 0;
            err_.clear();
            logLine("Begin stream attempt " + std::to_string(attempt + 1) + " range=" + (useRange ? "true" : "false") +
                    " haveBytes=" + std::to_string(haveBytes_) + " totalSize=" + std::to_string(totalSize_));
            StreamRequest req;
            req.url = g_.downloadUrl;
            req.authorization = auth_;
            req.useRange = useRange;
            req.startOffset = haveBytes_;
            req.totalSize = totalSize_;
            req.partSize = partSize_;
            req.tmpDir = tmpDir_;
            if (streamDownload(req, reporter_, cfg_, stop_, err_, lastHttpStatus_)) {
                return true;
            }
            logLine("Download attempt " + std::to_string(attempt + 1) + " failed: " + err_);
            // Take back what this failed attempt counted until the disk has been checked.
            reporter_.setFileDone(haveBytes_);
            if (stop_.load()) {
                return false;
            }
            // A dropped connection (sleep, Wi-Fi blip) is not the server's fault: wait for it, then
            // resume from the bytes already on disk without using up an attempt.
            const bool connectionWasLost = !internetConnected();
            if (connectionWasLost && !awaitConnection(reporter_, stop_)) {
                err_ = kNotConnectedMessage;
                return false;
            }
            if (!connectionWasLost) {
                attempt++;
                const int backoffMs = std::min(kRetryBackoffStepMs * attempt, kMaxRetryBackoffMs);
                std::this_thread::sleep_for(std::chrono::milliseconds(backoffMs));
            }
            if (lastHttpStatus_ == 404 && refreshMetadata()) {
                attempt = 0; // the URL was stale; fresh attempts with the new one
                continue;
            }
            resyncWithDisk();
        }
        return false;
    }

    // Move the finished temp folder to its final place and clean up the temp tree.
    bool moveIntoPlace() {
        // finalPath is inside this ROM's own folder, so anything already there under the same name is
        // an earlier incomplete or outdated copy of this file. Replace it: a renamed duplicate
        // ("name.nsp.<id>") is not recognised by DBI or emulators and leaves the stale copy behind.
        std::error_code ec;
        if (std::filesystem::exists(finalPath_, ec)) {
            logLine("Replacing existing output " + finalPath_.string());
            std::filesystem::remove_all(finalPath_, ec);
            if (ec) {
                return fail("Cannot replace existing file: " + ec.message());
            }
        }
        // Last check before the file is marked complete: exactly the server's size is on disk.
        const uint64_t onDisk = partBytesOnDisk(tmpDir_);
        if (totalSize_ > 0 && onDisk != totalSize_) {
            return fail("Downloaded " + std::to_string(onDisk) + " of " + std::to_string(totalSize_) +
                        " bytes; the file is incomplete");
        }
        logLine("Finalize: moving temp to " + finalPath_.string());
        if (!finalizeParts(tmpDir_, finalPath_.string())) {
            return fail("Finalize failed");
        }
        removeDirRecursive(tempRoot_);
        // Remove the now-empty <downloadDir>/temp/<platform>/<romId> folders as well.
        const std::filesystem::path stop = std::filesystem::path(cfg_.downloadDir) / "temp";
        removeEmptyParents(std::filesystem::path(tempRoot_).parent_path(), stop);
        removeEmptyParents(std::filesystem::path(tempRoot_).parent_path().parent_path(), stop);
        reporter_.setFileDone(totalSize_);
        logLine("File complete: " + (g_.fsName.empty() ? g_.title : g_.fsName));
        return true;
    }

    bool fail(const std::string& message) {
        err_ = message;
        return false;
    }

    Game g_;
    const DownloadFileSpec* spec_;
    DownloadReporter& reporter_;
    const Config& cfg_;
    std::atomic<bool>& stop_;

    std::string auth_;
    std::string baseDir_;
    std::string idSuffix_;
    std::filesystem::path finalPath_;
    std::string tempRoot_;
    std::string tmpDir_;
    std::string manifestPath_;
    Manifest manifest_;
    PreflightInfo pf_;
    int lastHttpStatus_{0}; // status of the last stream attempt; 404 means the URL went stale
    uint64_t originalSize_{0};
    uint64_t totalSize_{0};
    uint64_t partSize_{0};
    uint64_t haveBytes_{0};
    bool refreshedMetadata_{false};
    std::string err_;
};

// Two files that would be saved under the same name (FAT32 and exFAT ignore case) would overwrite
// each other while both are reported complete. Returns the clashing name, or an empty string.
std::string clashingOutputName(const DownloadBundle& b) {
    std::set<std::string> seen;
    for (const auto& f : b.files) {
        std::string name = sanitizeRelativePath(!f.relativePath.empty() ? f.relativePath : f.name);
        std::string key = name;
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seen.insert(key).second) {
            return name;
        }
    }
    return std::string();
}

} // namespace

bool downloadBundle(const DownloadBundle& bundle, DownloadReporter& reporter, const Config& cfg,
                    std::atomic<bool>& stop, std::string& error) {
    error.clear();
    if (bundle.files.empty()) {
        error = "No files to download";
        logLine("Bundle " + bundle.title + " has no files");
        return false;
    }
    const std::string clash = clashingOutputName(bundle);
    if (!clash.empty()) {
        error = "Two files in " + bundle.title + " would both be saved as \"" + clash + "\"";
        logLine(error);
        return false;
    }
    Game romIdentity;
    romIdentity.id = bundle.romId;
    romIdentity.title = bundle.title;
    romIdentity.platformSlug = bundle.platformSlug;
    // Until every file is finished the ROM must not look complete, even across restarts.
    markDownloadInProgress(cfg, romIdentity);
    for (size_t i = 0; i < bundle.files.size(); ++i) {
        const auto& f = bundle.files[i];
        Game g;
        g.id = bundle.romId;
        g.title = bundle.title;
        g.platformSlug = bundle.platformSlug;
        g.fsName = f.name;
        g.fileId = f.fileId;
        g.downloadUrl = f.url;
        g.sizeBytes = f.sizeBytes;
        reporter.beginFile(i, bundle.files.size(), f.sizeBytes);
        FileDownload file(g, &f, reporter, cfg, stop);
        if (!file.run()) {
            error = file.error().empty() ? "Download failed" : file.error();
            return false;
        }
    }
    clearDownloadInProgress(cfg, romIdentity);
    logLine("Download complete: " + bundle.title + " (" + std::to_string(bundle.files.size()) + " file" +
            (bundle.files.size() == 1 ? "" : "s") + ")");
    return true;
}

} // namespace romm
