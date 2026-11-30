#include "romm/account.hpp"
#include <algorithm>

namespace romm {
AccountController::AccountController(std::string path, PairingTransport transport) : path_(std::move(path)) {
    jobs_.start(
        [transport = std::move(transport)](const PairingRequest& req) { return requestPairing(req, transport); });
}

AccountController::~AccountController() {
    cancel();
    jobs_.stop();
}

bool AccountController::restore(Config& cfg, std::string& err) {
    const bool loaded = loadAccountRecord(path_, record_, err);
    if (loaded) {
        std::string normalized;
        if (cfg.serverUrl.empty() || record_.useSavedServer) {
            cfg.serverUrl = record_.credential.serverUrl;
        }
        if (normalizeServerUrl(cfg.serverUrl, normalized) && normalized == record_.credential.serverUrl) {
            cfg.serverUrl = normalized;
            if (record_.signedOut) {
                cfg.apiToken.clear();
                cfg.username.clear();
                cfg.password.clear();
            } else if (!record_.credential.accessToken.empty()) {
                cfg.apiToken = record_.credential.accessToken;
                cfg.deviceId = record_.credential.deviceId;
            }
        }
    }
    view_.serverUrl = cfg.serverUrl;
    view_.signedIn = !cfg.apiToken.empty() || !cfg.username.empty() || !cfg.password.empty();
    view_.phase = view_.signedIn ? AccountSnapshot::Phase::SignedIn : AccountSnapshot::Phase::Idle;
    view_.message = err.empty() ? (view_.signedIn ? "Account configured. A pairs this Switch with RomM."
                                                  : "Press A to pair this Switch with RomM.")
                                : err;
    return loaded || err.empty();
}

void AccountController::cancel() {
    if (cancellation_) {
        cancellation_->store(true);
    }
    jobs_.clearPending();
    ++generation_;
    inFlight_ = false;
    deviceCode_.clear();
    view_.userCode.clear();
    view_.verificationUrl.clear();
    view_.qrUrl.clear();
    view_.secondsRemaining = 0;
    pendingSave_.reset();
    view_.phase = view_.signedIn ? AccountSnapshot::Phase::SignedIn : AccountSnapshot::Phase::Idle;
    view_.message = "Pairing cancelled.";
}

bool AccountController::prepare(const std::string& server) {
    cancel();
    if (!normalizeServerUrl(server, serverUrl_)) {
        view_.phase = AccountSnapshot::Phase::Error;
        view_.message = "Enter a valid RomM server URL.";
        return false;
    }
    view_.serverUrl = serverUrl_;
    std::string err;
    if (record_.credential.clientIdentifier.empty() && !newClientIdentifier(record_.credential.clientIdentifier, err)) {
        view_.phase = AccountSnapshot::Phase::Error;
        view_.message = err;
        return false;
    }
    // Save the random installation identity before starting the network flow.
    // Existing credentials remain unchanged until the new token is durably saved.
    if (record_.credential.serverUrl.empty()) {
        record_.credential.serverUrl = serverUrl_;
        if (!saveAccountRecord(path_, record_, err)) {
            view_.phase = AccountSnapshot::Phase::Error;
            view_.message = err;
            return false;
        }
    }
    cancellation_ = std::make_shared<std::atomic<bool>>(false);
    return true;
}

void AccountController::submit(PairingRequest::Kind kind, const std::string& code) {
    PairingRequest request{kind, generation_, serverUrl_, record_.credential.clientIdentifier, code, cancellation_};
    request.saveAccess = saveAccess_;
    jobs_.submit(std::move(request));
    inFlight_ = true;
}

void AccountController::begin(const std::string& server, uint64_t) {
    if (pendingSave_) {
        persistCredential();
        return;
    }
    if (!prepare(server)) {
        return;
    }
    view_.phase = AccountSnapshot::Phase::Starting;
    view_.message = "Requesting a pairing code...";
    submit(PairingRequest::Kind::Begin, {});
}

void AccountController::exchange(const std::string& server, const std::string& code, uint64_t) {
    if (!prepare(server)) {
        return;
    }
    view_.phase = AccountSnapshot::Phase::Exchanging;
    view_.message = "Exchanging the token pairing code...";
    submit(PairingRequest::Kind::Exchange, code);
}

void AccountController::persistCredential() {
    if (!pendingSave_) {
        return;
    }
    AccountRecord next{*pendingSave_, false, record_.useSavedServer};
    std::string err;
    if (!saveAccountRecord(path_, next, err)) {
        view_.phase = AccountSnapshot::Phase::Error;
        view_.message = err + " Press A to retry saving.";
        return;
    }
    record_ = std::move(next);
    updated_ = record_.credential;
    pendingSave_.reset();
    deviceCode_.clear();
    view_.phase = AccountSnapshot::Phase::SignedIn;
    view_.signedIn = true;
    view_.userCode.clear();
    view_.verificationUrl.clear();
    view_.qrUrl.clear();
    view_.secondsRemaining = 0;
    view_.message = "Paired. Credentials saved for this RomM server.";
}

void AccountController::tick(uint64_t now) {
    if (auto result = jobs_.pollResult()) {
        if (result->generation == generation_) {
            inFlight_ = false;
            switch (result->kind) {
                case PairingResult::Kind::Initialized:
                    deviceCode_ = std::move(result->deviceCode);
                    view_.userCode = std::move(result->userCode);
                    // Show the link with the code in it: RomM's page opened without it says "no pairing
                    // code provided" instead of asking for one.
                    view_.verificationUrl = result->verificationUrlComplete;
                    view_.qrUrl = std::move(result->verificationUrlComplete);
                    intervalMs_ = result->interval * 1000;
                    expiresAtMs_ = now + result->expiresIn * 1000;
                    nextPollMs_ = now + intervalMs_;
                    view_.phase = AccountSnapshot::Phase::Waiting;
                    view_.message = "Scan the QR code or open the URL and approve this Switch.";
                    break;
                case PairingResult::Kind::Authorized:
                    pendingSave_ = std::move(result->credential);
                    persistCredential();
                    break;
                case PairingResult::Kind::Pending:
                    nextPollMs_ = now + intervalMs_;
                    break;
                case PairingResult::Kind::SlowDown:
                    intervalMs_ = std::min<uint64_t>(intervalMs_ + 5000, 300000);
                    nextPollMs_ = now + intervalMs_;
                    break;
                case PairingResult::Kind::Retry:
                    nextPollMs_ = now + std::max<uint64_t>(intervalMs_, 10000);
                    view_.message = "Connection interrupted. Waiting to retry pairing...";
                    break;
                case PairingResult::Kind::Denied:
                    view_.phase = AccountSnapshot::Phase::Denied;
                    view_.message = result->message;
                    deviceCode_.clear();
                    break;
                case PairingResult::Kind::Expired:
                    view_.phase = AccountSnapshot::Phase::Expired;
                    view_.message = result->message;
                    deviceCode_.clear();
                    break;
                case PairingResult::Kind::Failed:
                    view_.phase = AccountSnapshot::Phase::Error;
                    view_.message = result->message;
                    deviceCode_.clear();
                    break;
            }
        }
    }
    if (view_.phase != AccountSnapshot::Phase::Waiting) {
        return;
    }
    if (now >= expiresAtMs_) {
        cancel();
        view_.phase = AccountSnapshot::Phase::Expired;
        view_.message = "Pairing code expired. Press A to try again.";
        return;
    }
    view_.secondsRemaining = (expiresAtMs_ - now + 999) / 1000;
    if (!inFlight_ && now >= nextPollMs_) {
        submit(PairingRequest::Kind::Poll, deviceCode_);
    }
}

std::optional<DeviceCredential> AccountController::takeCredential() {
    auto out = std::move(updated_);
    updated_.reset();
    return out;
}

bool AccountController::forget(Config& cfg, std::string& err) {
    cancel();
    std::string server;
    if (!normalizeServerUrl(cfg.serverUrl, server)) {
        err = "No server configured.";
        return false;
    }
    if (record_.credential.clientIdentifier.empty() && !newClientIdentifier(record_.credential.clientIdentifier, err)) {
        return false;
    }
    AccountRecord next{{server, record_.credential.clientIdentifier, {}, {}, {}}, true, record_.useSavedServer};
    if (!saveAccountRecord(path_, next, err)) {
        return false;
    }
    record_ = std::move(next);
    cfg.apiToken.clear();
    cfg.deviceId.clear();
    cfg.username.clear();
    cfg.password.clear();
    updated_.reset();
    view_.signedIn = false;
    view_.phase = AccountSnapshot::Phase::Idle;
    view_.message = "Signed out on this Switch. Manage token revocation in RomM.";
    return true;
}

bool AccountController::selectServer(Config& cfg, const std::string& url, std::string& err) {
    std::string server;
    if (!normalizeServerUrl(url, server)) {
        err = "Enter a valid RomM server URL.";
        return false;
    }
    cancel();
    std::string identifier = record_.credential.clientIdentifier;
    if (identifier.empty() && !newClientIdentifier(identifier, err)) {
        return false;
    }
    AccountRecord next{{server, identifier, {}, {}, {}}, true, true};
    if (!saveAccountRecord(path_, next, err)) {
        return false;
    }
    record_ = std::move(next);
    cfg.serverUrl = server;
    cfg.apiToken.clear();
    cfg.deviceId.clear();
    cfg.username.clear();
    cfg.password.clear();
    updated_.reset();
    view_.serverUrl = server;
    view_.signedIn = false;
    view_.phase = AccountSnapshot::Phase::Idle;
    view_.message = "Server saved. Press A to pair this Switch.";
    return true;
}

} // namespace romm
