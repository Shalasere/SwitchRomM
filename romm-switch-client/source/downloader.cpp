#include "romm/downloader.hpp"

#include "romm/api.hpp"
#include "romm/auth.hpp"
#include "romm/download_storage.hpp"
#include "romm/download_transfer.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/manifest.hpp"
#include "romm/network.hpp"
#include "romm/queue_store.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <mutex>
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

struct DownloadContext {
    std::thread worker;
    std::atomic<bool> stopRequested{false};
    Status* status{nullptr};
    Config cfg;
};

DownloadContext gCtx; // the one download worker and what it works on

// If the connection is down, wait for it and say so on screen. Returns true when the network is up.
bool awaitConnection(Status& status) {
    if (internetConnected()) {
        return true;
    }
    logLine("No internet connection; waiting for Wi-Fi before continuing.");
    status.waitingForNetwork.store(true);
    const bool connected = waitForInternet(gCtx.stopRequested, kReconnectWait);
    status.waitingForNetwork.store(false);
    logLine(connected ? "Connection restored; continuing." : "Still no connection; giving up on this file.");
    return connected;
}

void recomputeTotals(Status& st) {
    uint64_t remaining = 0;
    for (auto& q : st.downloadQueue) {
        uint64_t sz = q.bundle.totalSize();
        if (sz == 0) {
            sz = q.game.sizeBytes;
        }
        remaining += sz;
    }
    st.totalDownloadBytes.store(st.totalDownloadedBytes.load() + remaining);
}

void setDownloadFailureState(Status& status, bool failed, const std::string& message) {
    withStatusLock(status, [&]() {
        status.lastDownloadFailed.store(failed);
        status.lastDownloadError = message;
        return 0;
    });
    postWorkerEvent(status, WorkerEvent{WorkerEventType::DownloadFailureState, failed, message});
}

// Downloads one file of a bundle into temp part files, resuming whatever is already there, then
// moves it into the ROM's folder. Failures are reported through setDownloadFailureState.
class FileDownload {
public:
    FileDownload(Game game, const DownloadFileSpec* spec, Status& status, const Config& cfg)
        : g_(std::move(game)), spec_(spec), status_(status), cfg_(cfg) {}

    bool run() {
        auth_ = authorizationForUrl(cfg_, g_.downloadUrl);
        downloadedBeforeFile_ = status_.totalDownloadedBytes.load();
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
        totalSize_ = status_.currentDownloadSize.load();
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
            const std::string message = err_.empty() ? "Download failed" : err_;
            setDownloadFailureState(status_, true, message);
            logLine("Download failed: " + message);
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
        status_.totalDownloadedBytes.fetch_add(spec_->sizeBytes);
        status_.currentDownloadedBytes.store(spec_->sizeBytes);
        return true;
    }

    bool runPreflight() {
        awaitConnection(status_);
        if (preflight(g_.downloadUrl, auth_, cfg_.httpTimeoutSeconds, gCtx.stopRequested, pf_)) {
            logLine("Preflight for " + g_.title + " len=" + std::to_string(pf_.contentLength) +
                    " ranges=" + (pf_.supportsRanges ? "true" : "false"));
            return true;
        }
        logLine("Preflight failed for " + g_.title + " (HEAD/Range probe). Aborting download.");
        if (!internetConnected()) {
            pf_.error = kNotConnectedMessage;
        }
        setDownloadFailureState(status_, true, pf_.error);
        // Leave a manifest with the reason so the failure still shows after a restart.
        Manifest failed = buildManifestFor(g_, g_.sizeBytes, partSizeFor(cfg_, g_.sizeBytes));
        failed.failureReason = pf_.error;
        writeManifestFile(manifestPath_, failed);
        return false;
    }

    // The server's size wins over RomM's metadata; adjust the progress totals to match.
    void applyServerSize() {
        uint64_t effectiveSize = pf_.contentLength ? pf_.contentLength : g_.sizeBytes;
        if (pf_.contentLength != 0 && pf_.contentLength != g_.sizeBytes) {
            logLine("Warning: server size " + std::to_string(pf_.contentLength) + " differs from metadata " +
                    std::to_string(g_.sizeBytes));
        }
        if (effectiveSize == 0) {
            effectiveSize = g_.sizeBytes;
        }
        std::lock_guard<std::mutex> lock(status_.mutex);
        status_.currentDownloadSize.store(effectiveSize);
        g_.sizeBytes = effectiveSize;
        if (!status_.downloadQueue.empty()) {
            // Replace the queued size so recomputeTotals uses the effective size.
            status_.downloadQueue.front().game.sizeBytes = effectiveSize;
        }
        const uint64_t curTotal = status_.totalDownloadBytes.load();
        if (curTotal >= originalSize_) {
            status_.totalDownloadBytes.store(curTotal - originalSize_ + effectiveSize);
        } else {
            status_.totalDownloadBytes.store(effectiveSize);
        }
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

    // Count the temp parts that match the manifest, drop the rest, and credit what is already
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
        {
            std::lock_guard<std::mutex> lock(status_.mutex);
            status_.currentDownloadSize.store(totalSize_);
            status_.currentDownloadedBytes.store(haveBytes_);
            status_.currentDownloadTitle = g_.title;
        }
        logLine("Resume state: haveBytes=" + std::to_string(haveBytes_) + " total=" + std::to_string(totalSize_) +
                " ranges=" + (pf_.supportsRanges ? "true" : "false"));
        // Count bytes already on disk toward the overall total so the bar does not go backwards.
        if (haveBytes_ > 0) {
            status_.totalDownloadedBytes.fetch_add(haveBytes_);
            creditedExisting_ = haveBytes_;
        }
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
        if (!enrichGameWithFiles(cfg_, g_, enrichErr, nullptr, &gCtx.stopRequested)) {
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
        creditedExisting_ = 0;
        status_.currentDownloadedBytes.store(0);
        status_.totalDownloadedBytes.store(downloadedBeforeFile_);
        status_.currentDownloadSize.store(g_.sizeBytes);
        {
            std::lock_guard<std::mutex> lock(status_.mutex);
            status_.currentDownloadTitle = g_.title;
        }
        if (!preflight(g_.downloadUrl, auth_, cfg_.httpTimeoutSeconds, gCtx.stopRequested, pf_)) {
            logLine("Preflight after refresh failed");
            err_ = pf_.error;
            return false;
        }
        logLine("Refresh succeeded; new URL=" + g_.downloadUrl + " len=" + std::to_string(pf_.contentLength));
        const uint64_t refreshedSize = pf_.contentLength ? pf_.contentLength : g_.sizeBytes;
        const uint64_t previousTotal = status_.totalDownloadBytes.load();
        status_.totalDownloadBytes.store((previousTotal >= totalSize_ ? previousTotal - totalSize_ : 0) +
                                         refreshedSize);
        totalSize_ = refreshedSize;
        g_.sizeBytes = totalSize_;
        partSize_ = partSizeFor(cfg_, totalSize_);
        manifest_ = buildManifestFor(g_, totalSize_, partSize_);
        writeManifestFile(manifestPath_, manifest_);
        status_.currentDownloadSize.store(totalSize_);
        return true;
    }

    // Without Range support a partial file cannot be continued; drop it and start from zero.
    void restartWithoutRange() {
        logLine("Server does not support Range; restarting download for " + g_.title);
        removeDirRecursive(tmpDir_);
        ensureDirectory(tmpDir_);
        if (creditedExisting_ > 0) {
            const uint64_t curTotal = status_.totalDownloadedBytes.load();
            if (curTotal >= creditedExisting_) {
                status_.totalDownloadedBytes.fetch_sub(creditedExisting_);
            } else {
                status_.totalDownloadedBytes.store(0);
            }
            creditedExisting_ = 0;
        }
        status_.currentDownloadedBytes.store(0);
        haveBytes_ = 0;
    }

    // After a failed attempt, continue from what actually reached the SD card.
    void resyncWithDisk() {
        if (!pf_.supportsRanges) {
            status_.currentDownloadedBytes.store(0);
            haveBytes_ = 0;
            return;
        }
        haveBytes_ = std::min<uint64_t>(partBytesOnDisk(tmpDir_), totalSize_);
        status_.currentDownloadedBytes.store(haveBytes_);
        // The overall count includes previously completed bundle files.
        status_.totalDownloadedBytes.store(downloadedBeforeFile_ + haveBytes_);
        creditedExisting_ = haveBytes_;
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
            err_ = "Server returned unexpected Content-Length (" + std::to_string(pf_.contentLength) + " bytes)";
            return fail(err_);
        }
        totalSize_ = status_.currentDownloadSize.load();
        return true;
    }

    // Up to three attempts. A lost connection waits for Wi-Fi without using an attempt; a 404
    // refreshes the URL once and starts the attempts again.
    bool transferWithRetries() {
        int attempt = 0;
        while (attempt < kMaxStreamAttempts && !gCtx.stopRequested.load()) {
            if (!pf_.supportsRanges && haveBytes_ > 0) {
                restartWithoutRange();
            }
            const bool useRange = pf_.supportsRanges && haveBytes_ > 0;
            err_.clear();
            const uint64_t totalBefore = status_.totalDownloadedBytes.load();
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
            if (streamDownload(req, status_, cfg_, gCtx.stopRequested, err_, lastHttpStatus_)) {
                return true;
            }
            logLine("Download attempt " + std::to_string(attempt + 1) + " failed: " + err_);
            // Take back the bytes this failed attempt counted, so overall never passes 100%.
            const uint64_t totalAfter = status_.totalDownloadedBytes.load();
            if (totalAfter > totalBefore) {
                status_.totalDownloadedBytes.fetch_sub(totalAfter - totalBefore);
            }
            status_.currentDownloadedBytes.store(haveBytes_);
            if (gCtx.stopRequested.load()) {
                return false;
            }
            // A dropped connection (sleep, Wi-Fi blip) is not the server's fault: wait for it, then
            // resume from the bytes already on disk without using up an attempt.
            const bool connectionWasLost = !internetConnected();
            if (connectionWasLost && !awaitConnection(status_)) {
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
        {
            std::lock_guard<std::mutex> lock(status_.mutex);
            status_.currentDownloadedBytes.store(totalSize_);
            status_.lastDownloadError.clear();
            status_.lastDownloadFailed.store(false);
        }
        logLine("File complete: " + (g_.fsName.empty() ? g_.title : g_.fsName));
        return true;
    }

    bool fail(const std::string& message) {
        setDownloadFailureState(status_, true, message);
        return false;
    }

    Game g_;
    const DownloadFileSpec* spec_;
    Status& status_;
    const Config& cfg_;

    std::string auth_;
    uint64_t downloadedBeforeFile_{0};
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
    uint64_t creditedExisting_{0}; // bytes from earlier sessions counted in the overall total
    bool refreshedMetadata_{false};
    std::string err_;
};

// Download a bundle (supports multiple files iteratively).
// Two files that would be saved under the same name (FAT32 and exFAT ignore case) would overwrite
// each other while both are reported complete. Returns the clashing name, or an empty string.
static std::string clashingOutputName(const DownloadBundle& b) {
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

bool downloadBundle(const DownloadBundle& bundle, Status& status, const Config& cfg) {
    const DownloadBundle& b = bundle;
    if (b.files.empty()) {
        logLine("Bundle has no files; falling back to single file from game metadata");
        return false;
    }
    const std::string clash = clashingOutputName(b);
    if (!clash.empty()) {
        const std::string message = "Two files in " + b.title + " would both be saved as \"" + clash + "\"";
        logLine(message);
        setDownloadFailureState(status, true, message);
        return false;
    }
    status.currentDownloadFileCount.store(b.files.size());
    Game romIdentity;
    romIdentity.id = b.romId;
    romIdentity.title = b.title;
    romIdentity.platformSlug = b.platformSlug;
    // Until every file is finished the ROM must not look complete, even across restarts.
    markDownloadInProgress(cfg, romIdentity);
    bool ok = true;
    for (size_t i = 0; i < b.files.size(); ++i) {
        const auto& f = b.files[i];
        Game g;
        g.id = b.romId;
        g.title = b.title;
        g.platformSlug = b.platformSlug;
        g.fsName = f.name;
        g.fileId = f.fileId;
        g.downloadUrl = f.url;
        g.sizeBytes = f.sizeBytes;
        status.currentDownloadIndex.store(static_cast<size_t>(i));
        if (!FileDownload(g, &f, status, cfg).run()) {
            ok = false;
            break;
        }
    }
    if (ok) {
        clearDownloadInProgress(cfg, romIdentity);
        logLine("Download complete: " + b.title + " (" + std::to_string(b.files.size()) + " file" +
                (b.files.size() == 1 ? "" : "s") + ")");
    }
    return ok;
}

// Background worker: processes the downloadQueue sequentially, updating Status.
void workerLoop() {
    Status* st = gCtx.status;
    Config cfg = gCtx.cfg;
    if (!st) {
        return;
    }
    // NOTE: this thread mutates Status; use Status::mutex to guard non-atomic fields.
    st->downloadWorkerRunning.store(true);
    {
        std::lock_guard<std::mutex> lock(st->mutex);
        st->downloadCompleted = false;
        st->totalDownloadBytes.store(0);
        st->totalDownloadedBytes.store(0);
        for (auto& q : st->downloadQueue) {
            uint64_t sz = q.bundle.totalSize();
            if (sz == 0) {
                sz = q.game.sizeBytes;
            }
            st->totalDownloadBytes.fetch_add(sz);
        }
        for (auto& q : st->downloadQueue) {
            q.state = QueueState::Pending;
        }
        st->downloadQueueRevision++;
    }
    setDownloadFailureState(*st, false, "");
    st->currentDownloadFileCount.store(0);
    logLine("Worker start, total bytes=" + std::to_string(st->totalDownloadBytes.load()));
    size_t failedItems = 0;
    std::string lastFailure;
    while (true) {
        QueueItem next;
        {
            std::lock_guard<std::mutex> lock(st->mutex);
            if (st->downloadQueue.empty() || gCtx.stopRequested.load()) {
                // Cleared under the same lock as the empty check: an item queued after this point
                // sees no running worker and starts a new one, instead of waiting for this one.
                st->downloadWorkerRunning.store(false);
                break;
            }
            st->currentDownloadIndex.store(0);
            next = st->downloadQueue.front(); // copy
            if (next.bundle.files.empty()) {
                next.bundle = singleFileBundle(next.game);
                st->downloadQueue.front().bundle = next.bundle;
            }
            // Prime UI fields for the next item.
            uint64_t bundleSize = next.bundle.totalSize();
            if (bundleSize == 0) {
                bundleSize = next.game.sizeBytes;
            }
            st->currentDownloadTitle = next.bundle.title.empty() ? next.game.title : next.bundle.title;
            st->currentDownloadSize.store(bundleSize);
            st->currentDownloadedBytes.store(0);
            st->currentDownloadFileCount.store(next.bundle.files.empty() ? 1 : next.bundle.files.size());
            st->downloadQueue.front().state = QueueState::Downloading;
            st->downloadQueueRevision++;
        }
        setDownloadFailureState(*st, false, "");
        if (!downloadBundle(next.bundle, *st, cfg)) {
            bool wasStopped = gCtx.stopRequested.load();
            logLine(std::string("Download failed or stopped for ") + next.game.title +
                    (wasStopped ? " (stop requested)" : ""));
            if (wasStopped) {
                setDownloadFailureState(*st, false, "");
            } else {
                ++failedItems;
                std::string errCopy;
                {
                    std::lock_guard<std::mutex> lock(st->mutex);
                    errCopy = st->lastDownloadError.empty() ? "Download failed" : st->lastDownloadError;
                }
                setDownloadFailureState(*st, true, errCopy);
                lastFailure = errCopy;
            }
            bool queueChanged = false;
            {
                std::lock_guard<std::mutex> lock(st->mutex);
                if (!st->downloadQueue.empty()) {
                    if (wasStopped) {
                        // Preserve interrupted item in active queue so restart/next run can resume.
                        st->downloadQueue.front().state = QueueState::Resumable;
                        st->downloadQueue.front().error = "Interrupted";
                        st->downloadQueueRevision++;
                        queueChanged = true;
                    } else {
                        st->downloadQueue.front().state = QueueState::Failed;
                        st->downloadQueue.front().error = st->lastDownloadError;
                        st->downloadHistory.push_back(st->downloadQueue.front());
                        st->downloadQueue.erase(st->downloadQueue.begin());
                        st->downloadQueueRevision++;
                        st->downloadHistoryRevision++;
                        queueChanged = true;
                    }
                }
                recomputeTotals(*st);
            }
            if (queueChanged) {
                std::string qerr;
                if (!saveQueueState(*st, qerr) && !qerr.empty()) {
                    logLine("Queue state save warning: " + qerr);
                }
            }
            continue;
        }
        bool queueChanged = false;
        {
            std::lock_guard<std::mutex> lock(st->mutex);
            if (!st->downloadQueue.empty()) {
                st->downloadQueue.front().state = QueueState::Completed;
                st->downloadHistory.push_back(st->downloadQueue.front());
                st->downloadQueue.erase(st->downloadQueue.begin());
                st->downloadQueueRevision++;
                st->downloadHistoryRevision++;
                queueChanged = true;
            }
            recomputeTotals(*st);
        }
        if (queueChanged) {
            std::string qerr;
            if (!saveQueueState(*st, qerr) && !qerr.empty()) {
                logLine("Queue state save warning: " + qerr);
            }
        }
    }
    st->currentDownloadFileCount.store(0);
    bool runFinished = false;
    {
        std::lock_guard<std::mutex> lock(st->mutex);
        runFinished = st->downloadQueue.empty() && !gCtx.stopRequested.load();
    }
    if (runFinished && failedItems == 0) {
        postWorkerEvent(*st, WorkerEvent{WorkerEventType::DownloadCompletion, false, ""});
        logLine("All downloads complete.");
    } else if (runFinished) {
        // A later success must not hide an earlier failure. One failure keeps its own message.
        const std::string summary =
            failedItems == 1 ? lastFailure
                             : std::to_string(failedItems) + " downloads failed; see Recent failures in the queue.";
        setDownloadFailureState(*st, true, summary);
        logLine("Downloads finished: " + summary);
    }
    logLine("Worker done.");
}

} // namespace

void startDownloadWorker(Status& status, const Config& cfg) {
    // If a previous worker finished but wasn't joined, clean it up now.
    if (gCtx.worker.joinable()) {
        if (status.downloadWorkerRunning.load()) {
            // Still running; do not start another.
            return;
        }
        gCtx.worker.join();
    }
    gCtx.stopRequested.store(false);
    gCtx.status = &status;
    gCtx.cfg = cfg;
    // Mark running before the thread exists: the main loop reaps (joins) any worker whose flag
    // is false, and joining one that has not started yet would block the UI for the whole queue.
    status.downloadWorkerRunning.store(true);
    gCtx.worker = std::thread(workerLoop);
}

void stopDownloadWorker() {
    gCtx.stopRequested.store(true);
    if (gCtx.worker.joinable()) {
        gCtx.worker.join();
    }
    gCtx.status = nullptr;
    gCtx.worker = std::thread(); // reset
}

void reapDownloadWorkerIfDone() {
    if (gCtx.worker.joinable()) {
        // Safe to join if the worker has finished (not running or stop requested).
        if (!gCtx.status || !gCtx.status->downloadWorkerRunning.load()) {
            gCtx.worker.join();
            gCtx.status = nullptr;
            gCtx.worker = std::thread();
        }
    }
}

} // namespace romm
