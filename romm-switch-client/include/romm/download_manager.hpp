#pragma once

// The download queue, its history, and the one worker thread that works through the queue.
//
// The UI thread sends commands (enqueue, remove, reorder, start, stop) and reads copies (progress,
// a window of queue rows, per-ROM states). The worker owns the progress of the current run. All
// of it sits behind this class's own lock. Nothing here touches Status, so the UI may call in while
// holding the Status lock without risking a deadlock.

#include "romm/config.hpp"
#include "romm/paths.hpp"
#include "romm/queue_item.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace romm {

// The optional startup speed test, shown in the header until a download measures its own speed.
enum class SpeedTestState { NotRun, Running, Failed, Done };

// One consistent copy of the current (or last) run's progress.
struct DownloadProgress {
    bool running{false};
    bool waitingForNetwork{false}; // the connection dropped; waiting for Wi-Fi
    bool completed{false};         // the last run downloaded everything in the queue
    bool failed{false};            // the current item, or the finished run, failed
    std::string error;             // why, when `failed`
    std::string title;             // the item being downloaded
    size_t fileIndex{0};           // the file within that item's bundle (0-based)
    size_t fileCount{0};
    uint64_t fileBytes{0};
    uint64_t fileDone{0};
    uint64_t totalBytes{0}; // the whole run: finished items, the current one, and those waiting
    uint64_t totalDone{0};
    double speedMBps{0.0}; // last measured throughput: the speed test's, then the current download's
    SpeedTestState speedTest{SpeedTestState::NotRun};
};

// What one frame of the queue and downloading screens needs.
struct QueueSnapshot {
    DownloadProgress progress;
    uint64_t revision{0};
    size_t queueCount{0};
    size_t historyCount{0};
    uint64_t queueTotalBytes{0};
    size_t rowsStart{0};
    std::vector<QueueItem> rows;
    size_t failedCount{0};
    std::vector<QueueItem> recentFailed; // oldest first
};

class DownloadManager {
public:
    explicit DownloadManager(std::string statePath = kQueueStatePath);
    ~DownloadManager(); // stops the worker
    DownloadManager(const DownloadManager&) = delete;
    DownloadManager& operator=(const DownloadManager&) = delete;

    // Startup: interrupted downloads from the temp folder become history, then the saved queue is
    // restored and saved again in the current format.
    void loadSaved(const Config& cfg);

    // Add an item. False when that ROM is already queued or was downloaded this session.
    bool enqueue(QueueItem item);
    // Remove or swap waiting items; the worker's current item never moves.
    bool removePending(size_t index, std::string* removedTitle = nullptr);
    bool swapPending(size_t a, size_t b);
    bool isPending(size_t index) const;
    // Index of the first waiting item, or the queue size when none is waiting.
    size_t firstPendingIndex() const;
    // Where a ROM sits in the queue now; positions shift whenever the worker finishes an item.
    std::optional<size_t> indexOf(const std::string& gameId) const;
    std::string idAt(size_t index) const;

    // Start working through the queue. False when it is empty or a run is already going.
    bool start(const Config& cfg);
    // Ask the worker to stop and wait for it. The current item stays queued as resumable.
    void stop();
    // Join a worker that has finished on its own, so a new run can start.
    void reapIfDone();
    // Save the queue; failures are logged.
    void persist();

    // Downloads report their throughput here; the startup speed test reports its state and result.
    void setSpeed(double mbps);
    void setSpeedTestState(SpeedTestState state);

    bool running() const { return running_.load(); }

    bool queueEmpty() const;
    size_t queueSize() const;
    size_t historySize() const;
    // Changes whenever the queue or history changes.
    uint64_t revision() const;
    DownloadProgress progress() const;
    // Progress plus up to `maxRows` queue rows starting at `rowsStart`, and the last
    // `maxRecentFailures` failed items.
    QueueSnapshot snapshot(size_t rowsStart, size_t maxRows, size_t maxRecentFailures) const;
    // Each ROM's latest state: history first, then the live queue on top.
    std::unordered_map<std::string, QueueState> statesById() const;

private:
    class Reporter;
    friend class Reporter;

    void workerLoop();
    void beginRunLocked();
    void beginItemLocked(QueueItem& item);
    void finishItem(bool ok, bool stopped, const std::string& error, size_t& failedItems, std::string& lastFailure);
    void finishRunLocked(size_t failedItems, const std::string& lastFailure);
    DownloadProgress progressLocked() const;

    const std::string statePath_;
    mutable std::mutex mutex_; // guards everything below except the atomics
    std::mutex persistMutex_;  // one queue save at a time, in the order the copies were taken

    std::vector<QueueItem> queue_;
    std::vector<QueueItem> history_;
    uint64_t revision_{0};

    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    Config cfg_; // the worker's copy, set before it starts

    // The run's progress. Totals are computed from these when read, never kept as running sums.
    bool completed_{false};
    bool failed_{false};
    std::string error_;
    std::string title_;
    size_t fileIndex_{0};
    size_t fileCount_{0};
    uint64_t runFinishedBytes_{0}; // items completed in this run
    uint64_t bundleBytes_{0};      // the current item, with server sizes for files seen so far
    uint64_t bundleDoneBefore_{0}; // finished files of the current item
    uint64_t fileBytes_{0};
    std::atomic<uint64_t> fileDone_{0};
    std::atomic<bool> waiting_{false};
    double speedMBps_{0.0};
    SpeedTestState speedTest_{SpeedTestState::NotRun};
};

} // namespace romm
