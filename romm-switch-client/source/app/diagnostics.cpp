#include "romm/app/diagnostics.hpp"

#include "romm/api.hpp"
#include "romm/app/app.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/text.hpp"

#include <SDL2/SDL.h>

#include <vector>

namespace romm {

namespace {

const char* yesNo(bool value) {
    return value ? "yes" : "no";
}

// Any cheap authenticated request will do; one platform keeps the response tiny.
ServerProbeResult probeServer(const ServerProbeRequest& req) {
    ServerProbeResult out;
    out.generation = req.generation;
    std::string body;
    std::string err;
    ErrorInfo info;
    if (!fetchBinary(req.config, req.config.serverUrl + "/api/platforms?limit=1", body, err, &info)) {
        out.detail = err;
        out.errorInfo = info;
        return out;
    }
    out.ok = true;
    out.detail = "HTTP OK";
    return out;
}

} // namespace

void startDiagnosticsWorker(ServerProbeWorker& worker) {
    worker.start(probeServer);
}

void requestServerProbe(App& app) {
    ServerProbeRequest req{};
    req.config = app.session.snapshot();
    {
        Status& status = app.status;
        std::lock_guard<std::mutex> lock(status.mutex);
        req.generation = ++status.diagnosticsProbeGeneration;
        status.diagnosticsProbeInFlight = true;
        status.diagnosticsLastProbeMs = SDL_GetTicks();
        status.diagnosticsLastProbeDetail.clear();
    }
    app.serverProbe.submit(req);
}

void pollServerProbe(App& app) {
    auto probe = app.serverProbe.pollResult();
    if (!probe) {
        return;
    }
    Status& status = app.status;
    std::lock_guard<std::mutex> lock(status.mutex);
    if (probe->generation != status.diagnosticsProbeGeneration) {
        return;
    }
    status.diagnosticsProbeInFlight = false;
    status.diagnosticsServerReachableKnown = true;
    status.diagnosticsServerReachable = probe->ok;
    status.diagnosticsLastProbeMs = SDL_GetTicks();
    status.diagnosticsLastProbeDetail =
        probe->ok ? probe->detail : probe->detail + " (" + errorCodeLabel(probe->errorInfo.code) + ")";
}

void abandonServerProbe(App& app) {
    ++app.status.diagnosticsProbeGeneration;
    app.status.diagnosticsProbeInFlight = false;
}

void exportDiagnosticsSummary(App& app) {
    const Config& config = app.config;
    const Status& status = app.status;
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        lines.push_back("Diagnostics Summary");
        lines.push_back("View=" + std::string(ui::viewName(status.currentView)));
        lines.push_back("ServerURL=" + config.serverUrl);
        lines.push_back("DownloadDir=" + config.downloadDir);
        lines.push_back("TimeoutSec=" + std::to_string(config.httpTimeoutSeconds));
        lines.push_back(std::string("Fat32Safe=") + (config.fat32Safe ? "true" : "false"));
        lines.push_back("LogLevel=" + config.logLevel);
        lines.push_back("CurrentPlatformSlug=" + status.currentPlatformSlug);
        lines.push_back("ROMsVisible=" + std::to_string(status.roms.size()) +
                        " ROMsAll=" + std::to_string(status.romsAll.size()));
        lines.push_back("ROMFilter=" + std::string(romFilterLabel(status.romFilter)) +
                        " Sort=" + std::string(romSortLabel(status.romSort)) + " Search=" + status.romSearchQuery);
        lines.push_back("Queue=" + std::to_string(status.downloadQueue.size()) +
                        " History=" + std::to_string(status.downloadHistory.size()) +
                        " WorkerRunning=" + yesNo(status.downloadWorkerRunning.load()));
        lines.push_back(std::string("ServerReachableKnown=") + yesNo(status.diagnosticsServerReachableKnown) +
                        " Reachable=" + yesNo(status.diagnosticsServerReachable) +
                        " ProbeInFlight=" + yesNo(status.diagnosticsProbeInFlight));
        if (!status.diagnosticsLastProbeDetail.empty()) {
            lines.push_back("ProbeDetail=" + status.diagnosticsLastProbeDetail);
        }
        lines.push_back("LastErrorType=" + std::string(errorCategoryLabel(status.lastErrorInfo.category)) + "/" +
                        errorCodeLabel(status.lastErrorInfo.code));
        if (!status.lastError.empty()) {
            lines.push_back("LastErrorDetail=" + status.lastError);
        }
        lines.push_back("SD_Free=" + humanSize(getFreeSpace(config.downloadDir)));
    }
    logLine("=== BEGIN DIAGNOSTICS SUMMARY ===");
    for (const auto& line : lines) {
        logLine(line);
    }
    logLine("=== END DIAGNOSTICS SUMMARY ===");
}

} // namespace romm
