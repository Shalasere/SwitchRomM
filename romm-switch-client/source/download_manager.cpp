#include "romm/download_manager.hpp"

#include "romm/download_storage.hpp"
#include "romm/file_download.hpp"
#include "romm/logger.hpp"
#include "romm/queue_policy.hpp"
#include "romm/queue_store.hpp"

#include <algorithm>
#include <utility>

namespace romm {

namespace {

std::string itemTitle(const QueueItem& item) {
    return item.bundle.title.empty() ? item.game.title : item.bundle.title;
}

bool isFailure(QueueState state) {
    return state == QueueState::Failed || state == QueueState::Cancelled;
}

} // namespace

// The worker's progress reports, applied to the manager's run state.
class DownloadManager::Reporter : public DownloadReporter {
public:
    explicit Reporter(DownloadManager& m) : m_(m) {}

    void beginFile(size_t index, size_t count, uint64_t plannedSize) override {
        std::lock_guard<std::mutex> lock(m_.mutex_);
        // Every earlier file has finished, at the size the server reported for it.
        m_.bundleDoneBefore_ = index == 0 ? 0 : m_.bundleDoneBefore_ + m_.fileBytes_;
        m_.fileIndex_ = index;
        m_.fileCount_ = count;
        m_.fileBytes_ = plannedSize;
        m_.fileDone_.store(0);
    }

    void setFileSize(uint64_t bytes) override {
        std::lock_guard<std::mutex> lock(m_.mutex_);
        const uint64_t others = m_.bundleBytes_ >= m_.fileBytes_ ? m_.bundleBytes_ - m_.fileBytes_ : 0;
        m_.bundleBytes_ = others + bytes;
        m_.fileBytes_ = bytes;
    }

    void setFileDone(uint64_t bytes) override { m_.fileDone_.store(bytes); }

    void addBytes(uint64_t bytes) override { m_.fileDone_.fetch_add(bytes); }

    void setWaitingForNetwork(bool waiting) override { m_.waiting_.store(waiting); }

    void setSpeed(double mbps) override { m_.setSpeed(mbps); }

private:
    DownloadManager& m_;
};

DownloadManager::DownloadManager(std::string statePath) : statePath_(std::move(statePath)) {}

DownloadManager::~DownloadManager() {
    stop();
}

void DownloadManager::loadSaved(const Config& cfg) {
    bool loaded = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string error;
        if (!loadLocalManifests(cfg, queue_, history_, error) && !error.empty()) {
            logWarn("Manifest load warning: " + error);
        }
        loaded = loadQueueState(cfg, queue_, history_, error, statePath_);
        if (!loaded && !error.empty()) {
            logWarn("Queue state load warning: " + error);
        }
        revision_++;
    }
    if (loaded) {
        persist(); // rewrite it in the current format
    }
}

bool DownloadManager::enqueue(QueueItem item) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!canEnqueueGame(queue_, history_, item.game)) {
        return false;
    }
    item.state = QueueState::Pending;
    queue_.push_back(std::move(item));
    completed_ = false; // new work is waiting, so the last run's "all done" no longer applies
    revision_++;
    return true;
}

bool DownloadManager::removePending(size_t index, std::string* removedTitle) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= queue_.size() || queue_[index].state != QueueState::Pending) {
        return false;
    }
    if (removedTitle) {
        *removedTitle = queue_[index].game.title;
    }
    queue_.erase(queue_.begin() + static_cast<std::ptrdiff_t>(index));
    revision_++;
    return true;
}

bool DownloadManager::swapPending(size_t a, size_t b) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (a >= queue_.size() || b >= queue_.size() || queue_[a].state != QueueState::Pending ||
        queue_[b].state != QueueState::Pending) {
        return false;
    }
    std::swap(queue_[a], queue_[b]);
    revision_++;
    return true;
}

bool DownloadManager::isPending(size_t index) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index < queue_.size() && queue_[index].state == QueueState::Pending;
}

std::optional<size_t> DownloadManager::indexOf(const std::string& gameId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < queue_.size(); ++i) {
        if (queue_[i].game.id == gameId) {
            return i;
        }
    }
    return std::nullopt;
}

std::string DownloadManager::idAt(size_t index) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index < queue_.size() ? queue_[index].game.id : std::string();
}

size_t DownloadManager::firstPendingIndex() const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(queue_.begin(), queue_.end(),
                           [](const QueueItem& item) { return item.state == QueueState::Pending; });
    return static_cast<size_t>(it - queue_.begin());
}

bool DownloadManager::start(const Config& cfg) {
    if (worker_.joinable()) {
        if (running_.load()) {
            return false;
        }
        worker_.join();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        beginRunLocked();
        // Set before the thread exists, so reapIfDone never joins a worker that has not started.
        running_.store(true);
    }
    cfg_ = cfg;
    stop_.store(false);
    logLine("Starting downloads: " + std::to_string(queueSize()) + " items, " + std::to_string(progress().totalBytes) +
            " bytes");
    worker_ = std::thread([this]() { workerLoop(); });
    return true;
}

void DownloadManager::stop() {
    stop_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void DownloadManager::reapIfDone() {
    if (worker_.joinable() && !running_.load()) {
        worker_.join();
    }
}

void DownloadManager::persist() {
    // Taken before the copy, so a save never overwrites a newer one.
    std::lock_guard<std::mutex> persistLock(persistMutex_);
    std::vector<QueueItem> queue;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue = queue_;
    }
    std::string error;
    if (!saveQueueState(queue, error, statePath_) && !error.empty()) {
        logWarn("Queue state save warning: " + error);
    }
}

void DownloadManager::setSpeed(double mbps) {
    std::lock_guard<std::mutex> lock(mutex_);
    speedMBps_ = mbps;
}

void DownloadManager::setSpeedTestState(SpeedTestState state) {
    std::lock_guard<std::mutex> lock(mutex_);
    speedTest_ = state;
}

bool DownloadManager::queueEmpty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.empty();
}

size_t DownloadManager::queueSize() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

size_t DownloadManager::historySize() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return history_.size();
}

uint64_t DownloadManager::revision() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return revision_;
}

DownloadProgress DownloadManager::progress() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return progressLocked();
}

DownloadProgress DownloadManager::progressLocked() const {
    DownloadProgress p;
    p.running = running_.load();
    p.waitingForNetwork = waiting_.load();
    p.completed = completed_;
    p.failed = failed_;
    p.error = error_;
    p.title = title_;
    p.fileIndex = fileIndex_;
    p.fileCount = fileCount_;
    p.fileBytes = fileBytes_;
    p.fileDone = fileDone_.load();
    p.speedMBps = speedMBps_;
    p.speedTest = speedTest_;
    // Finished items, the item in progress (with the server's sizes), and everything waiting.
    p.totalBytes = runFinishedBytes_;
    p.totalDone = runFinishedBytes_;
    for (const auto& item : queue_) {
        if (item.state == QueueState::Downloading) {
            p.totalBytes += bundleBytes_;
            p.totalDone += bundleDoneBefore_ + p.fileDone;
        } else {
            p.totalBytes += plannedBytes(item);
        }
    }
    return p;
}

QueueSnapshot DownloadManager::snapshot(size_t rowsStart, size_t maxRows, size_t maxRecentFailures) const {
    QueueSnapshot snap;
    std::lock_guard<std::mutex> lock(mutex_);
    snap.progress = progressLocked();
    snap.revision = revision_;
    snap.queueCount = queue_.size();
    snap.historyCount = history_.size();
    for (const auto& item : queue_) {
        snap.queueTotalBytes += plannedBytes(item);
    }
    snap.rowsStart = std::min(rowsStart, queue_.size());
    const size_t rows = std::min(maxRows, queue_.size() - snap.rowsStart);
    snap.rows.assign(queue_.begin() + static_cast<std::ptrdiff_t>(snap.rowsStart),
                     queue_.begin() + static_cast<std::ptrdiff_t>(snap.rowsStart + rows));
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
        if (!isFailure(it->state)) {
            continue;
        }
        snap.failedCount++;
        if (snap.recentFailed.size() < maxRecentFailures) {
            snap.recentFailed.push_back(*it);
        }
    }
    std::reverse(snap.recentFailed.begin(), snap.recentFailed.end());
    return snap;
}

std::unordered_map<std::string, QueueState> DownloadManager::statesById() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_map<std::string, QueueState> states;
    states.reserve(queue_.size() + history_.size());
    for (const auto* list : {&history_, &queue_}) {
        for (const auto& item : *list) {
            if (!item.game.id.empty()) {
                states[item.game.id] = item.state;
            }
        }
    }
    return states;
}

// One place resets a run: the totals, the outcome of the last run, and every item's state.
void DownloadManager::beginRunLocked() {
    completed_ = false;
    failed_ = false;
    error_.clear();
    runFinishedBytes_ = 0;
    for (auto& item : queue_) {
        item.state = QueueState::Pending;
    }
    beginItemLocked(queue_.front());
}

void DownloadManager::beginItemLocked(QueueItem& item) {
    if (item.bundle.files.empty()) {
        item.bundle = singleFileBundle(item.game);
    }
    item.state = QueueState::Downloading;
    title_ = itemTitle(item);
    bundleBytes_ = plannedBytes(item);
    bundleDoneBefore_ = 0;
    fileIndex_ = 0;
    fileCount_ = std::max<size_t>(1, item.bundle.files.size());
    fileBytes_ = item.bundle.files.empty() ? bundleBytes_ : item.bundle.files.front().sizeBytes;
    fileDone_.store(0);
    // A failure shows until the next item starts; the run's summary comes at the end.
    failed_ = false;
    error_.clear();
    revision_++;
}

void DownloadManager::workerLoop() {
    Reporter reporter(*this);
    size_t failedItems = 0;
    std::string lastFailure;
    while (true) {
        QueueItem current;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (queue_.empty() || stop_.load()) {
                finishRunLocked(failedItems, lastFailure);
                // Cleared with the outcome under one lock, so the UI never sees an idle worker
                // without the run's result.
                running_.store(false);
                break;
            }
            if (queue_.front().state != QueueState::Downloading) {
                beginItemLocked(queue_.front());
            }
            current = queue_.front();
        }
        std::string error;
        const bool ok = downloadBundle(current.bundle, reporter, cfg_, stop_, error);
        const bool stopped = !ok && stop_.load();
        if (!ok) {
            logLine("Download " + std::string(stopped ? "stopped" : "failed") + " for " + itemTitle(current) +
                    (stopped ? "" : ": " + error));
        }
        finishItem(ok, stopped, error, failedItems, lastFailure);
        persist();
    }
    logLine("Worker done.");
}

void DownloadManager::finishItem(bool ok, bool stopped, const std::string& error, size_t& failedItems,
                                 std::string& lastFailure) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.empty()) {
        return;
    }
    QueueItem& item = queue_.front();
    if (stopped) {
        // Stays first in the queue so the next run (or the next launch) resumes it.
        item.state = QueueState::Resumable;
        item.error = "Interrupted";
        failed_ = false;
        error_.clear();
    } else {
        if (ok) {
            item.state = QueueState::Completed;
            item.error.clear();
            runFinishedBytes_ += bundleBytes_;
        } else {
            // What reached the SD card stays counted, so the overall bar does not jump back.
            runFinishedBytes_ += bundleDoneBefore_ + fileDone_.load();
            item.state = QueueState::Failed;
            item.error = error.empty() ? "Download failed" : error;
            failed_ = true;
            error_ = item.error;
            ++failedItems;
            lastFailure = item.error;
        }
        history_.push_back(item);
        queue_.erase(queue_.begin());
    }
    bundleBytes_ = 0;
    bundleDoneBefore_ = 0;
    fileBytes_ = 0;
    fileDone_.store(0);
    revision_++;
}

void DownloadManager::finishRunLocked(size_t failedItems, const std::string& lastFailure) {
    if (stop_.load() && !queue_.empty() && queue_.front().state == QueueState::Downloading) {
        // Stopped before the worker began the first item.
        queue_.front().state = QueueState::Resumable;
        queue_.front().error = "Interrupted";
        revision_++;
    }
    if (!queue_.empty() || stop_.load()) {
        return; // stopped early: no verdict on the run
    }
    if (failedItems == 0) {
        completed_ = true;
        logLine("All downloads complete.");
        return;
    }
    // A later success must not hide an earlier failure. One failure keeps its own message.
    failed_ = true;
    error_ = failedItems == 1 ? lastFailure
                              : std::to_string(failedItems) + " downloads failed; see Recent failures in the queue.";
    logError("Downloads finished: " + error_);
}

} // namespace romm
