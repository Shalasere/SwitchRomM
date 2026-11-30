#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/latest_job_worker.hpp"

#include <cstdint>
#include <string>

// The DIAGNOSTICS screen: a background "is the server reachable?" probe, and a summary of the
// app's state written to the log for support requests.
namespace romm {

struct App;

struct ServerProbeRequest {
    Config config;
    uint64_t generation{0};
};

struct ServerProbeResult {
    uint64_t generation{0};
    bool ok{false};
    std::string detail;
    ErrorInfo errorInfo{};
};

using ServerProbeWorker = LatestJobWorker<ServerProbeRequest, ServerProbeResult>;

void startDiagnosticsWorker(ServerProbeWorker& worker);

void requestServerProbe(App& app);
void pollServerProbe(App& app);
// Stop waiting for a probe that is still running (its result will be ignored).
void abandonServerProbe(App& app);

void exportDiagnosticsSummary(App& app);

} // namespace romm
