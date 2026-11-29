#pragma once

#include "romm/errors.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace romm {

// Shown when a request fails while the console has no internet connection.
constexpr const char* kNotConnectedMessage = "Not connected to the internet. Check Wi-Fi in System Settings.";

// True when the console reports a working internet connection (nifm). Off the Switch, and if
// nifm cannot answer, the network is assumed to be up so requests report their own errors.
inline bool internetConnected() {
#ifdef __SWITCH__
    NifmInternetConnectionType type{};
    u32 strength = 0;
    NifmInternetConnectionStatus state{};
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &state))) {
        return true;
    }
    return state == NifmInternetConnectionStatus_Connected;
#else
    return true;
#endif
}

// Wait for the connection to come back, e.g. after the console wakes from sleep and Wi-Fi is
// still reconnecting. Returns true once connected; false on cancel or timeout.
inline bool waitForInternet(const std::atomic<bool>& cancel, std::chrono::milliseconds timeout) {
    constexpr auto kPollInterval = std::chrono::milliseconds(500);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!internetConnected()) {
        if (cancel.load() || std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(kPollInterval);
    }
    return true;
}

// A request failed: when the console is offline, say that rather than blaming the server.
inline void explainIfOffline(ErrorInfo& info) {
    if (!internetConnected()) {
        info.category = ErrorCategory::Network;
        info.code = ErrorCode::ConnectFailure;
        info.retryable = true;
        info.userMessage = kNotConnectedMessage;
    }
}

} // namespace romm
