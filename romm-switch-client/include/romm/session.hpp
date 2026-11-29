#pragma once
#include "romm/config.hpp"
#include <mutex>

namespace romm {
// Network jobs take a value snapshot. The UI remains the sole session writer.
class SessionConfig {
public:
    Config snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return config_;
    }

    void replace(const Config& config) {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = config;
    }

private:
    mutable std::mutex mutex_;
    Config config_;
};
} // namespace romm
