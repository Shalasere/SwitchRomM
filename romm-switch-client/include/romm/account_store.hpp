#pragma once
#include "romm/device_credential.hpp"

namespace romm {
struct AccountRecord {
    DeviceCredential credential;
    bool signedOut{false};
    bool useSavedServer{false};
};

constexpr const char* kAccountPath = "sdmc:/switch/romm_switch_client/auth.json";
bool loadAccountRecord(const std::string& path, AccountRecord& out, std::string& err);
bool saveAccountRecord(const std::string& path, const AccountRecord& record, std::string& err);
bool newClientIdentifier(std::string& out, std::string& err);
} // namespace romm
