#include "romm/pairing.hpp"
#include "romm/api.hpp"
#include "romm/json_helpers.hpp"
#include "romm/version.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace romm {
static uint64_t seconds(const mini::Object& obj, const char* key, uint64_t maximum) {
    auto it = obj.find(key);
    if (it == obj.end() || it->second.type != mini::Value::Type::Number || !std::isfinite(it->second.number) ||
        it->second.number < 1 || static_cast<uint64_t>(it->second.number) > maximum) {
        return 0;
    }
    return static_cast<uint64_t>(it->second.number);
}

PairingResult requestPairing(const PairingRequest& req, const PairingTransport& transport) {
    PairingResult out;
    out.generation = req.generation;
    std::string server;
    if (!normalizeServerUrl(req.serverUrl, server)) {
        out.message = "Enter a valid RomM server URL.";
        return out;
    }
    HttpRequestOptions opts;
    opts.timeoutSec = 15;
    opts.maxBodyBytes = 64 * 1024;
    opts.cancelRequested = req.cancelled.get();
    std::string path;
    if (req.kind == PairingRequest::Kind::Begin) {
        path = "/api/auth/device/init";
        opts.requestBody =
            "{\"client_device_identifier\":" + jsonQuote(req.clientIdentifier) +
            ",\"name\":\"SwitchRomM\",\"client\":\"switchromm\",\"platform\":\"switch\",\"client_version\":" +
            jsonQuote(appVersion()) + ",\"requested_scopes\":[\"platforms.read\",\"roms.read\"]}";
    } else if (req.kind == PairingRequest::Kind::Poll) {
        path = "/api/auth/device/token";
        opts.requestBody = "{\"device_code\":" + jsonQuote(req.code) + "}";
    } else {
        std::string code;
        for (unsigned char c : req.code) {
            if (c != '-' && !std::isspace(c)) {
                code += static_cast<char>(c);
            }
        }
        if (code.size() != 8 ||
            !std::all_of(code.begin(), code.end(), [](unsigned char c) { return std::isdigit(c); })) {
            out.message = "Enter the 8-digit token pairing code from RomM.";
            return out;
        }
        path = "/api/client-tokens/exchange";
        opts.requestBody = "{\"code\":" + jsonQuote(code) + "}";
    }
    HttpTransaction tx;
    std::string err;
    if (!transport("POST", server + path, {{"Accept", "application/json"}, {"Content-Type", "application/json"}}, opts,
                   tx, err)) {
        out.kind = req.kind == PairingRequest::Kind::Poll ? PairingResult::Kind::Retry : PairingResult::Kind::Failed;
        out.message = "Cannot reach RomM. Check the connection and try again.";
        return out;
    }
    mini::Object obj;
    const bool parsed = mini::parse(tx.body, obj);
    auto detail = parsed ? jsonString(obj, "detail") : std::string();
    const int code = tx.parsed.statusCode;
    if (req.kind == PairingRequest::Kind::Poll && (code == 400 || code == 429 || code >= 500)) {
        if (detail == "authorization_pending") {
            out.kind = PairingResult::Kind::Pending;
        } else if (detail == "slow_down" || code == 429) {
            out.kind = PairingResult::Kind::SlowDown;
        } else if (detail == "access_denied") {
            out.kind = PairingResult::Kind::Denied;
            out.message = "Pairing was denied in RomM.";
        } else if (detail == "expired_token") {
            out.kind = PairingResult::Kind::Expired;
            out.message = "Pairing code expired. Press A to try again.";
        } else if (code >= 500) {
            out.kind = PairingResult::Kind::Retry;
        } else {
            out.message = "RomM rejected the pairing request.";
        }
        return out;
    }
    if (code < 200 || code >= 300 || !parsed) {
        if (code == 404 || code == 405) {
            out.message = req.kind == PairingRequest::Kind::Exchange
                              ? "Code expired or already used. Create a new token pairing code in RomM."
                              : "Device pairing is unavailable. Use a token pairing code (Y).";
        } else if (code == 429) {
            out.message = "Too many pairing attempts. Wait before trying again.";
        } else {
            out.message = "RomM rejected pairing (HTTP " + std::to_string(code) + ").";
        }
        return out;
    }
    if (req.kind == PairingRequest::Kind::Begin) {
        out.deviceCode = jsonString(obj, "device_code");
        out.userCode = jsonString(obj, "user_code");
        auto path = jsonString(obj, "verification_path");
        auto complete = jsonString(obj, "verification_path_complete");
        out.expiresIn = seconds(obj, "expires_in", 3600);
        out.interval = seconds(obj, "interval", 300);
        // Never display a server-supplied off-origin verification URL.
        if (out.deviceCode.empty() || out.deviceCode.size() > 128 || out.userCode.empty() || out.userCode.size() > 32 ||
            path.rfind("/pair/device", 0) != 0 || complete.rfind("/pair/device?", 0) != 0 || !out.expiresIn ||
            !out.interval || path.find_first_of("\r\n") != std::string::npos ||
            complete.find_first_of("\r\n") != std::string::npos) {
            out.message = "RomM returned an invalid pairing response.";
            return out;
        }
        // Verification paths are relative to the origin, not a configured API subpath.
        auto slash = server.find('/', server.find("://") + 3);
        auto origin = server.substr(0, slash);
        out.verificationUrl = origin + path;
        out.verificationUrlComplete = origin + complete;
        out.kind = PairingResult::Kind::Initialized;
        return out;
    }
    auto token = jsonString(obj, req.kind == PairingRequest::Kind::Exchange ? "raw_token" : "access_token");
    if (token.empty() || token.size() > 8192 || token.find_first_of("\r\n\t ") != std::string::npos) {
        out.message = "RomM returned an invalid token.";
        return out;
    }
    auto scopes = obj.find("scopes");
    bool platforms = false, roms = false;
    if (scopes != obj.end() && scopes->second.type == mini::Value::Type::Array) {
        for (const auto& scope : scopes->second.array) {
            if (scope.type != mini::Value::Type::String) {
                continue;
            }
            platforms |= scope.str == "platforms.read";
            roms |= scope.str == "roms.read";
        }
    }
    if (!platforms || !roms) {
        out.message = "Approve platforms.read and roms.read permissions in RomM.";
        return out;
    }
    out.kind = PairingResult::Kind::Authorized;
    out.credential = {server, req.clientIdentifier, token, jsonString(obj, "device_id"), jsonString(obj, "expires_at")};
    return out;
}
} // namespace romm
