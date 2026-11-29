#pragma once
#include <string>

namespace romm {
struct DeviceCredential {
    std::string serverUrl, clientIdentifier, accessToken, deviceId, expiresAt;
};
} // namespace romm
