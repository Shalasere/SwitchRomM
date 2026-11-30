#include "catch.hpp"
#include "romm/account.hpp"
#include "romm/json.hpp"
#include "romm/session.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
const std::string initBody =
    R"({"device_code":"secret-device-code","user_code":"ABCD-EFGH","verification_path":"/pair/device","verification_path_complete":"/pair/device?user_code=ABCD-EFGH","expires_in":600,"interval":5})";
const std::string tokenBody =
    R"({"access_token":"rmm_fixture","device_id":"device-1","scopes":["platforms.read","roms.read"],"expires_at":null})";

romm::PairingTransport reply(int status, const std::string& body) {
    return [=](const auto&, const auto&, const auto&, const auto&, auto& out, auto&) {
        out.parsed.statusCode = status;
        out.body = body;
        return true;
    };
}

romm::PairingRequest request(romm::PairingRequest::Kind kind) {
    return {kind,
            7,
            "https://romm.example/",
            "installation-id",
            "secret-device-code",
            std::make_shared<std::atomic<bool>>(false)};
}

struct Temp {
    std::filesystem::path root;

    Temp() {
        auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() / ("switchromm-account-" + std::to_string(tick));
        std::filesystem::create_directories(root);
    }

    ~Temp() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::string path() const { return (root / "auth.json").string(); }
};

template <typename Predicate>
void until(romm::AccountController& c, uint64_t now, Predicate predicate) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do {
        c.tick(now);
        if (predicate()) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    REQUIRE(predicate());
}

// {"detail": "<detail>"} as RomM sends it for pairing errors.
std::string detailBody(const std::string& detail) {
    romm::json::Builder b;
    romm::json::Node root = b.object();
    root.set("detail", detail);
    return b.write(root);
}
} // namespace

TEST_CASE("Pairing init sends JSON metadata without existing credentials") {
    auto req = request(romm::PairingRequest::Kind::Begin);
    auto tx = [&](const auto& method, const auto& url, const auto& headers, const auto& options, auto& out, auto&) {
        REQUIRE(method == "POST");
        REQUIRE(url == "https://romm.example/api/auth/device/init");
        REQUIRE(options.cancelRequested == req.cancelled.get());
        for (const auto& h : headers) {
            REQUIRE(h.first != "Authorization");
        }
        romm::json::Document body;
        REQUIRE(body.parse(options.requestBody));
        REQUIRE(body.root()["client_device_identifier"].stringOr() == "installation-id");
        REQUIRE(body.root()["requested_scopes"].size() == 2);
        out.parsed.statusCode = 201;
        out.body = initBody;
        return true;
    };
    auto result = romm::requestPairing(req, tx);
    REQUIRE(result.kind == romm::PairingResult::Kind::Initialized);
    REQUIRE(result.generation == 7);
    REQUIRE(result.interval == 5);
    REQUIRE(result.verificationUrlComplete == "https://romm.example/pair/device?user_code=ABCD-EFGH");
}

TEST_CASE("Pairing rejects invalid verification paths and timing") {
    auto req = request(romm::PairingRequest::Kind::Begin);
    for (
        auto body :
        {std::string("{}"),
         std::string(
             R"({"device_code":"secret","user_code":"short","verification_path":"https://evil/pair","verification_path_complete":"https://evil/pair","expires_in":600,"interval":5})"),
         std::string(
             R"({"device_code":"secret","user_code":"short","verification_path":"/pair/device","verification_path_complete":"/pair/device?user_code=short","expires_in":0,"interval":0})")}) {
        REQUIRE(romm::requestPairing(req, reply(201, body)).kind == romm::PairingResult::Kind::Failed);
    }
}

TEST_CASE("Pairing maps pending slow-down denial and expiry") {
    auto req = request(romm::PairingRequest::Kind::Poll);
    for (auto pair : {std::make_pair("authorization_pending", romm::PairingResult::Kind::Pending),
                      std::make_pair("slow_down", romm::PairingResult::Kind::SlowDown),
                      std::make_pair("access_denied", romm::PairingResult::Kind::Denied),
                      std::make_pair("expired_token", romm::PairingResult::Kind::Expired)}) {
        auto result = romm::requestPairing(req, reply(400, detailBody(pair.first)));
        REQUIRE(result.kind == pair.second);
    }
    REQUIRE(romm::requestPairing(req, reply(429, "{}")).kind == romm::PairingResult::Kind::SlowDown);
    REQUIRE(romm::requestPairing(req, reply(503, "{}")).kind == romm::PairingResult::Kind::Retry);
}

TEST_CASE("Pairing validates approved scopes and keeps secrets out of messages") {
    auto req = request(romm::PairingRequest::Kind::Poll);
    auto result = romm::requestPairing(req, reply(200, tokenBody));
    REQUIRE(result.kind == romm::PairingResult::Kind::Authorized);
    REQUIRE(result.credential.accessToken == "rmm_fixture");
    REQUIRE(result.message.find("rmm_fixture") == std::string::npos);
    REQUIRE(romm::requestPairing(req, reply(200, R"({"access_token":"secret","scopes":["roms.read"]})")).kind ==
            romm::PairingResult::Kind::Failed);
    auto bad = romm::requestPairing(req, reply(401, R"({"detail":"sensitive-server-body"})"));
    REQUIRE(bad.message.find("sensitive-server-body") == std::string::npos);
}

TEST_CASE("Short-code exchange normalizes input and uses raw_token response") {
    auto req = request(romm::PairingRequest::Kind::Exchange);
    req.code = "1234-5678";
    auto tx = [&](const auto&, const auto& url, const auto&, const auto& options, auto& out, auto&) {
        REQUIRE(url == "https://romm.example/api/client-tokens/exchange");
        REQUIRE(options.requestBody == R"({"code":"12345678"})");
        out.parsed.statusCode = 200;
        out.body = R"({"raw_token":"rmm_short","scopes":["roms.read","platforms.read"]})";
        return true;
    };
    REQUIRE(romm::requestPairing(req, tx).credential.accessToken == "rmm_short");
    req.code = "not-a-code";
    REQUIRE(romm::requestPairing(req, reply(200, tokenBody)).kind == romm::PairingResult::Kind::Failed);
}

TEST_CASE("Account store commits server-bound credentials with rollback") {
    Temp tmp;
    std::string err;
    romm::AccountRecord record{{"https://romm.example/", "installation", "rmm_fixture", "device", ""}, false}, loaded;
    REQUIRE(romm::saveAccountRecord(tmp.path(), record, err));
    REQUIRE(romm::loadAccountRecord(tmp.path(), loaded, err));
    REQUIRE(loaded.credential.accessToken == record.credential.accessToken);
    REQUIRE(loaded.credential.serverUrl == "https://romm.example");
    // A temp left by an interrupted save (power loss) must not block every later save.
    std::ofstream(tmp.path() + ".tmp") << "occupied";
    record.credential.accessToken = "replacement";
    REQUIRE(romm::saveAccountRecord(tmp.path(), record, err));
    REQUIRE(romm::loadAccountRecord(tmp.path(), loaded, err));
    REQUIRE(loaded.credential.accessToken == "replacement");
}

TEST_CASE("Account restoration is server bound and sign-out suppresses legacy credentials") {
    Temp tmp;
    std::string err;
    REQUIRE(romm::saveAccountRecord(
        tmp.path(), {{"https://one.example", "installation", "rmm_fixture", "device", ""}, false}, err));
    romm::AccountController account(tmp.path());
    romm::Config cfg;
    cfg.serverUrl = "https://two.example";
    cfg.apiToken = "configured";
    REQUIRE(account.restore(cfg, err));
    REQUIRE(cfg.apiToken == "configured");
    cfg.serverUrl = "https://one.example";
    REQUIRE(account.restore(cfg, err));
    REQUIRE(cfg.apiToken == "rmm_fixture");
    REQUIRE(account.forget(cfg, err));
    REQUIRE(cfg.apiToken.empty());
    cfg.username = "legacy";
    cfg.password = "legacy";
    cfg.apiToken = "legacy";
    REQUIRE(account.restore(cfg, err));
    REQUIRE(cfg.username.empty());
    REQUIRE(cfg.password.empty());
    REQUIRE(cfg.apiToken.empty());
}

TEST_CASE("Account flow polls at server interval and persists an authorized result") {
    Temp tmp;
    std::atomic<int> polls{0};
    auto transport = [&](const auto&, const auto& url, const auto&, const auto&, auto& out, auto&) {
        if (url.find("/init") != std::string::npos) {
            out.parsed.statusCode = 201;
            out.body = initBody;
        } else {
            ++polls;
            out.parsed.statusCode = 200;
            out.body = tokenBody;
        }
        return true;
    };
    romm::AccountController account(tmp.path(), transport);
    account.begin("https://romm.example", 1000);
    until(account, 1000, [&] { return account.snapshot().phase == romm::AccountSnapshot::Phase::Waiting; });
    account.tick(5999);
    REQUIRE(polls.load() == 0);
    until(account, 6000, [&] { return account.snapshot().signedIn; });
    REQUIRE(polls.load() == 1);
    auto credential = account.takeCredential();
    REQUIRE(credential.has_value());
    REQUIRE(credential->accessToken == "rmm_fixture");
    REQUIRE_FALSE(account.takeCredential().has_value());
    REQUIRE(account.snapshot().qrUrl.empty());
    romm::AccountRecord record;
    std::string err;
    REQUIRE(romm::loadAccountRecord(tmp.path(), record, err));
}

TEST_CASE("Cancellation ignores late token responses") {
    Temp tmp;
    std::atomic<bool> entered{false}, release{false};
    auto transport = [&](const auto&, const auto&, const auto&, const auto&, auto& out, auto&) {
        entered = true;
        while (!release.load()) {
            std::this_thread::yield();
        }
        out.parsed.statusCode = 200;
        out.body = tokenBody;
        return true;
    };
    romm::AccountController account(tmp.path(), transport);
    account.exchange("https://romm.example", "12345678", 0);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!entered.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    account.cancel();
    release = true;
    for (int i = 0; i < 30; ++i) {
        account.tick(1000);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE_FALSE(account.takeCredential().has_value());
    romm::AccountRecord record;
    std::string err;
    REQUIRE(romm::loadAccountRecord(tmp.path(), record, err));
    REQUIRE(record.credential.accessToken.empty());
}

TEST_CASE("Session jobs receive value snapshots") {
    romm::SessionConfig session;
    romm::Config cfg;
    cfg.apiToken = "old";
    session.replace(cfg);
    auto job = session.snapshot();
    cfg.apiToken = "new";
    session.replace(cfg);
    REQUIRE(job.apiToken == "old");
    REQUIRE(session.snapshot().apiToken == "new");
}

TEST_CASE("Server URL validation excludes embedded credentials and query strings") {
    std::string normalized;
    REQUIRE(romm::normalizeServerUrl("romm.example/", normalized));
    REQUIRE(normalized == "https://romm.example");
    REQUIRE_FALSE(romm::normalizeServerUrl("https://user:password@romm.example", normalized));
    REQUIRE_FALSE(romm::normalizeServerUrl("https://romm.example?token=secret", normalized));
}

TEST_CASE("Denied and expired pairing stop polling") {
    for (auto detail : {std::string("access_denied"), std::string("expired_token")}) {
        Temp tmp;
        std::atomic<int> calls{0};
        auto tx = [&](const auto&, const auto& url, const auto&, const auto&, auto& out, auto&) {
            ++calls;
            out.parsed.statusCode = url.find("/init") != std::string::npos ? 201 : 400;
            out.body = out.parsed.statusCode == 201 ? initBody : detailBody(detail);
            return true;
        };
        romm::AccountController account(tmp.path(), tx);
        account.begin("https://romm.example", 0);
        until(account, 0, [&] { return account.snapshot().phase == romm::AccountSnapshot::Phase::Waiting; });
        until(account, 5000, [&] { return account.snapshot().phase != romm::AccountSnapshot::Phase::Waiting; });
        account.tick(50000);
        REQUIRE(calls.load() == 2);
    }
}

TEST_CASE("Polling backs off on slow_down and expires locally") {
    Temp tmp;
    std::atomic<int> polls{0};
    auto tx = [&](const auto&, const auto& url, const auto&, const auto&, auto& out, auto&) {
        if (url.find("/init") != std::string::npos) {
            out.parsed.statusCode = 201;
            out.body = initBody;
        } else {
            ++polls;
            out.parsed.statusCode = 400;
            out.body = R"({"detail":"slow_down"})";
        }
        return true;
    };
    romm::AccountController account(tmp.path(), tx);
    account.begin("https://romm.example", 0);
    until(account, 0, [&] { return account.snapshot().phase == romm::AccountSnapshot::Phase::Waiting; });
    until(account, 5000, [&] { return polls.load() == 1; });
    // Drain the result before checking the next scheduled poll.
    for (int i = 0; i < 20; ++i) {
        account.tick(5000);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    account.tick(14999);
    REQUIRE(polls.load() == 1);
    account.tick(600001);
    REQUIRE(account.snapshot().phase == romm::AccountSnapshot::Phase::Expired);
    REQUIRE_FALSE(account.takeCredential().has_value());
}

TEST_CASE("A one-time token can be saved again after an SD staging failure") {
    Temp tmp;
    auto tx = [&](const auto&, const auto& url, const auto&, const auto&, auto& out, auto&) {
        if (url.find("/init") != std::string::npos) {
            out.parsed.statusCode = 201;
            out.body = initBody;
        } else {
            out.parsed.statusCode = 200;
            out.body = tokenBody;
        }
        return true;
    };
    romm::AccountController account(tmp.path(), tx);
    account.begin("https://romm.example", 0);
    until(account, 0, [&] { return account.snapshot().phase == romm::AccountSnapshot::Phase::Waiting; });
    // A folder where the temp file goes makes staging fail, like a write-protected or full card.
    std::filesystem::create_directories(tmp.path() + ".tmp/blocked");
    until(account, 5000, [&] { return account.snapshot().phase == romm::AccountSnapshot::Phase::Error; });
    REQUIRE_FALSE(account.takeCredential().has_value());
    std::filesystem::remove_all(tmp.path() + ".tmp");
    account.begin("https://romm.example", 5001);
    REQUIRE(account.takeCredential().has_value());
}

TEST_CASE("An explicitly selected server persists without forwarding an old token") {
    Temp tmp;
    romm::AccountController account(tmp.path());
    romm::Config cfg;
    cfg.serverUrl = "https://old.example";
    cfg.apiToken = "old-token";
    std::string error;
    REQUIRE(account.selectServer(cfg, "https://new.example/", error));
    REQUIRE(cfg.apiToken.empty());
    romm::Config next;
    next.serverUrl = "https://old.example";
    next.apiToken = "old-token";
    REQUIRE(account.restore(next, error));
    REQUIRE(next.serverUrl == "https://new.example");
    REQUIRE(next.apiToken.empty());
    REQUIRE(account.explicitlySignedOut());
}

TEST_CASE("Account recovery completes a staged rename or restores its backup") {
    Temp tmp;
    std::string error;
    romm::AccountRecord old{{"https://romm.example", "id", "old-token", "device", ""}, false};
    romm::AccountRecord fresh = old;
    fresh.credential.accessToken = "new-token";
    REQUIRE(romm::saveAccountRecord(tmp.path(), old, error));
    const auto staging = (tmp.root / "staged.json").string();
    REQUIRE(romm::saveAccountRecord(staging, fresh, error));
    std::filesystem::rename(tmp.path(), tmp.path() + ".bak");
    std::filesystem::rename(staging, tmp.path() + ".tmp");
    romm::AccountRecord loaded;
    REQUIRE(romm::loadAccountRecord(tmp.path(), loaded, error));
    REQUIRE(loaded.credential.accessToken == "new-token");
    REQUIRE_FALSE(std::filesystem::exists(tmp.path() + ".bak"));
    std::filesystem::rename(tmp.path(), tmp.path() + ".bak");
    std::ofstream(tmp.path() + ".tmp") << "{truncated";
    REQUIRE(romm::loadAccountRecord(tmp.path(), loaded, error));
    REQUIRE(loaded.credential.accessToken == "new-token");
    REQUIRE_FALSE(std::filesystem::exists(tmp.path() + ".tmp"));
}
