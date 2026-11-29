#include "romm/downloader.hpp"

namespace romm {

// The unit tests link the real storage code (download_storage.cpp) but not the worker, which
// needs libnx and the network. These stand in for the worker's entry points.

void startDownloadWorker(Status& status, const Config& cfg) {
    (void)cfg;
    status.downloadWorkerRunning.store(true);
}

void stopDownloadWorker() {}

void reapDownloadWorkerIfDone() {}

} // namespace romm
