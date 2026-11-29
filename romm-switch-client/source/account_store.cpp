#include "romm/account_store.hpp"
#include "romm/server_url.hpp"
#include "romm/json_helpers.hpp"
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
namespace romm {
static bool readAccountRecordFile(const std::string& path, AccountRecord& out, std::string& err) {
    out = {};
    err.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        if (ec) {
            err = "Cannot read saved account.";
        }
        return false;
    }
    if (std::filesystem::file_size(path, ec) > 64 * 1024 || ec) {
        err = "Saved account is invalid.";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    mini::Object obj;
    if (!input || !mini::parse(body, obj)) {
        err = "Cannot read saved account.";
        return false;
    }
    auto version = obj.find("version");
    if (version == obj.end() || version->second.type != mini::Value::Type::Number || version->second.number != 1) {
        err = "Unsupported account file version.";
        return false;
    }
    auto selected = obj.find("use_saved_server");
    out.useSavedServer =
        selected != obj.end() && selected->second.type == mini::Value::Type::Bool && selected->second.boolean;
    auto server = jsonString(obj, "server_url");
    std::string normalized;
    if (!normalizeServerUrl(server, normalized)) {
        err = "Saved server URL is invalid.";
        return false;
    }
    out.credential = {normalized, jsonString(obj, "client_identifier"), jsonString(obj, "access_token"),
                      jsonString(obj, "device_id"), jsonString(obj, "expires_at")};
    auto signedOut = obj.find("signed_out");
    out.signedOut =
        signedOut != obj.end() && signedOut->second.type == mini::Value::Type::Bool && signedOut->second.boolean;
    if (out.credential.clientIdentifier.empty() || out.credential.clientIdentifier.size() > 255 ||
        out.credential.accessToken.size() > 8192 ||
        out.credential.accessToken.find_first_of("\r\n\t ") != std::string::npos) {
        err = "Saved account is invalid.";
        out = {};
        return false;
    }
    return true;
}

bool loadAccountRecord(const std::string& path, AccountRecord& out, std::string& err) {
    const auto temp = path + ".tmp", backup = path + ".bak";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        AccountRecord staged;
        std::string stagedError;
        // A flushed, complete staged record can finish an interrupted commit.
        if (readAccountRecordFile(temp, staged, stagedError)) {
            if (std::rename(temp.c_str(), path.c_str()) != 0) {
                err = "Cannot recover staged account credentials.";
                return false;
            }
        } else if (std::filesystem::exists(backup, ec) && !ec) {
            if (std::rename(backup.c_str(), path.c_str()) != 0) {
                err = "Cannot recover the previous account.";
                return false;
            }
        }
    }
    if (!readAccountRecordFile(path, out, err)) {
        return false;
    }
    // With a verified committed record, leftovers from this single writer are stale.
    std::remove(temp.c_str());
    std::remove(backup.c_str());
    return true;
}

bool saveAccountRecord(const std::string& path, const AccountRecord& record, std::string& err) {
    err.clear();
    const auto& c = record.credential;
    std::string normalized;
    if (!normalizeServerUrl(c.serverUrl, normalized) || c.clientIdentifier.empty()) {
        err = "Cannot save an invalid account.";
        return false;
    }
    const std::string data = "{\"version\":1,\"server_url\":" + jsonQuote(normalized) +
                             ",\"client_identifier\":" + jsonQuote(c.clientIdentifier) +
                             ",\"access_token\":" + jsonQuote(c.accessToken) +
                             ",\"device_id\":" + jsonQuote(c.deviceId) + ",\"expires_at\":" + jsonQuote(c.expiresAt) +
                             ",\"signed_out\":" + (record.signedOut ? "true" : "false") +
                             ",\"use_saved_server\":" + (record.useSavedServer ? "true" : "false") + "}\n";
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }
    if (ec) {
        err = "Cannot create the account directory.";
        return false;
    }
    // One application writer, so any existing temp is a leftover from an interrupted save (power
    // loss, say). Remove it rather than fail every later save; O_EXCL still refuses to follow a
    // staging symlink that appears in between.
    const auto temp = path + ".tmp";
    std::remove(temp.c_str());
    int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        err = "Cannot stage account credentials. Check SD space or an existing auth.json.tmp.";
        return false;
    }
    size_t written = 0;
    bool ok = true;
    while (written < data.size()) {
        auto n = write(fd, data.data() + written, data.size() - written);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            ok = false;
            break;
        }
        written += static_cast<size_t>(n);
    }
    if (ok && fsync(fd) != 0) {
        ok = false;
    }
    if (close(fd) != 0) {
        ok = false;
    }
    // Horizon/libnx rename does not replace an existing destination. Journal the
    // previous file so both renames have unused destinations and startup can recover.
    const auto backup = path + ".bak";
    bool movedPrevious = false;
    if (ok && std::filesystem::exists(path, ec)) {
        if (std::filesystem::exists(backup, ec) || ec || std::rename(path.c_str(), backup.c_str()) != 0) {
            ok = false;
        } else {
            movedPrevious = true;
        }
    }
    if (ok && std::rename(temp.c_str(), path.c_str()) != 0) {
        ok = false;
    }
    if (!ok) {
        if (movedPrevious) {
            // Keep both recovery files if restoring the previous record also fails.
            if (std::rename(backup.c_str(), path.c_str()) != 0) {
                err = "Account save interrupted. Restart to recover auth.json.tmp/auth.json.bak.";
                return false;
            }
        }
        std::remove(temp.c_str());
        err = "Cannot save account credentials. Existing credentials were kept.";
        return false;
    }
    if (movedPrevious) {
        std::remove(backup.c_str());
    }
    return true;
}

bool newClientIdentifier(std::string& out, std::string& err) {
    unsigned char bytes[16];
#ifdef __SWITCH__
    randomGet(bytes, sizeof(bytes));
#else
    std::ifstream random("/dev/urandom", std::ios::binary);
    if (!random.read(reinterpret_cast<char*>(bytes), sizeof(bytes))) {
        err = "Cannot create a device identifier.";
        return false;
    }
#endif
    static const char* hex = "0123456789abcdef";
    out = "switchromm-";
    for (unsigned char b : bytes) {
        out += hex[b >> 4];
        out += hex[b & 15];
    }
    err.clear();
    return true;
}
} // namespace romm
