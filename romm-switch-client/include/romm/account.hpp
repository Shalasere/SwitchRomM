#pragma once
#include "romm/account_store.hpp"
#include "romm/pairing.hpp"
#include "romm/account_model.hpp"
#include "romm/config.hpp"
#include "romm/latest_job_worker.hpp"
#include <optional>

namespace romm {
class AccountController {
public:
    explicit AccountController(std::string path = kAccountPath, PairingTransport transport = httpRequestBuffered);
    ~AccountController();
    bool restore(Config& config, std::string& err);

    // Ask for save-sync permissions in later pairings (the Settings screen's save sync switch).
    void setSaveAccess(bool wanted) {
        saveAccess_ = wanted;
        view_.saveAccess = wanted;
    }

    void begin(const std::string& serverUrl, uint64_t nowMs);
    void exchange(const std::string& serverUrl, const std::string& code, uint64_t nowMs);
    void tick(uint64_t nowMs);
    void cancel();

    void shutdown() {
        cancel();
        jobs_.stop();
    }

    void showError(const std::string& message, bool rejectedCredential = false) {
        cancel();
        view_.phase = AccountSnapshot::Phase::Error;
        view_.message = message;
        if (rejectedCredential) {
            view_.signedIn = false;
        }
    }

    bool forget(Config& config, std::string& err);
    bool selectServer(Config& config, const std::string& serverUrl, std::string& err);

    bool explicitlySignedOut() const { return record_.signedOut && view_.serverUrl == record_.credential.serverUrl; }

    AccountSnapshot snapshot() const { return view_; } // main-thread only

    std::optional<DeviceCredential> takeCredential();

private:
    bool saveAccess_{false};
    bool prepare(const std::string& serverUrl);
    void submit(PairingRequest::Kind kind, const std::string& code);
    void persistCredential();
    std::string path_, serverUrl_, deviceCode_;
    AccountRecord record_;
    AccountSnapshot view_;
    uint64_t generation_{0}, expiresAtMs_{0}, nextPollMs_{0}, intervalMs_{5000};
    bool inFlight_{false};
    std::shared_ptr<std::atomic<bool>> cancellation_;
    std::optional<DeviceCredential> pendingSave_, updated_;
    LatestJobWorker<PairingRequest, PairingResult> jobs_;
};
} // namespace romm
