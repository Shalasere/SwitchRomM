#pragma once
#include <cstdint>
#include <string>

namespace romm {
// This presentation model never contains access tokens or the secret device code.
struct AccountSnapshot {
    enum class Phase { Idle, Starting, Waiting, Exchanging, SignedIn, Denied, Expired, Error } phase{Phase::Idle};
    std::string serverUrl, userCode, verificationUrl, qrUrl, message;
    bool signedIn{false};
    bool saveAccess{false}; // pairing also asks for save access (save sync is on)
    uint64_t secondsRemaining{0};
};
} // namespace romm
