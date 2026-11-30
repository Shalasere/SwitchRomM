#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace romm {

struct Config;

// Download up to testBytes from cfg.speedTestUrl and measure the throughput in MB/s.
// Returns false with outError set when it fails. Setting *cancel stops it early.
bool runSpeedTest(const Config& cfg, uint64_t testBytes, double& mbpsOut, std::string& outError,
                  std::atomic<bool>* cancel = nullptr);

} // namespace romm
