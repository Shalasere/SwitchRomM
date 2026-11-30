#include "catch.hpp"
#include "config_test_helpers.hpp"
#include "romm/config.hpp"

TEST_CASE(".env config parses required fields") {
    const std::string env = "server_url=http://example.com\n"
                            "download_dir=sdmc:/romm_cache/switch\n"
                            "log_level=debug\n"
                            "http_timeout_seconds=15\n"
                            "speed_test_url=http://speed.test/file\n";

    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.serverUrl == "http://example.com");
    REQUIRE(cfg.downloadDir == "sdmc:/romm_cache/switch");
    REQUIRE(cfg.logLevel == "debug");
    REQUIRE(cfg.httpTimeoutSeconds == 15);
    REQUIRE(cfg.speedTestUrl == "http://speed.test/file");
}

TEST_CASE(".env config accepts speed_test_url optional") {
    const std::string env = "server_url=http://example.com\n"
                            "download_dir=sdmc:/romm_cache/switch\n"
                            "speed_test_url=\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.speedTestUrl.empty());
}

TEST_CASE(".env config rejects missing required fields") {
    const std::string env = "server_url=http://example.com\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE_FALSE(ok);
    REQUIRE_FALSE(err.empty());
}

TEST_CASE(".env config accepts https scheme") {
    const std::string env = "server_url=https://good\n"
                            "download_dir=sdmc:/romm_cache/switch\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.serverUrl == "https://good");
}

TEST_CASE(".env config rejects unsupported scheme") {
    const std::string env = "server_url=ftp://bad\n"
                            "download_dir=sdmc:/romm_cache/switch\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE_FALSE(ok);
    REQUIRE(err == "server_url must start with http:// or https://.");
}

TEST_CASE(".env config normalizes booleans and log level") {
    const std::string env = "server_url=http://ok\n"
                            "download_dir=sdmc:/romm_cache/switch\n"
                            "fat32_safe=Yes\n"
                            "log_level=DeBuG\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.fat32Safe == true);
    REQUIRE(cfg.logLevel == "debug");
}

TEST_CASE(".env config ignores comments (full-line and inline)") {
    const std::string env = "# full line comment\n"
                            "  ; also a comment with leading whitespace\n"
                            "export server_url=http://example.com   # trailing comment\n"
                            "download_dir=sdmc:/romm_cache/switch ; another trailing comment\n"
                            "password=abc#123\n"
                            "username=\"user;name\" # comment after quoted value\n"
                            "log_level=info\n";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromEnv(env, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.serverUrl == "http://example.com");
    REQUIRE(cfg.downloadDir == "sdmc:/romm_cache/switch");
    REQUIRE(cfg.password == "abc#123");   // no whitespace before '#', so keep it
    REQUIRE(cfg.username == "user;name"); // ';' inside quotes is part of the value
    REQUIRE(cfg.logLevel == "info");
}

TEST_CASE("config.json parses canonical schema v1") {
    const std::string json = "{"
                             "\"schema_version\":1,"
                             "\"server_url\":\"http://example.com\","
                             "\"download_dir\":\"sdmc:/romm_cache/switch\","
                             "\"log_level\":\"DeBuG\","
                             "\"http_timeout_seconds\":17"
                             "}";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromJson(json, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.schemaVersion == 1);
    REQUIRE(cfg.serverUrl == "http://example.com");
    REQUIRE(cfg.downloadDir == "sdmc:/romm_cache/switch");
    REQUIRE(cfg.logLevel == "debug");
    REQUIRE(cfg.httpTimeoutSeconds == 17);
}

TEST_CASE("config.json accepts https server_url") {
    const std::string json = "{"
                             "\"schema_version\":1,"
                             "\"server_url\":\"https://example.com\","
                             "\"download_dir\":\"sdmc:/romm_cache/switch\""
                             "}";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromJson(json, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.serverUrl == "https://example.com");
}

TEST_CASE("config.json migrates legacy keys when schema is missing") {
    const std::string json = "{"
                             "\"SERVER_URL\":\"http://example.com\","
                             "\"DOWNLOAD_DIR\":\"sdmc:/romm_cache/switch\","
                             "\"LOG_LEVEL\":\"INFO\""
                             "}";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromJson(json, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.schemaVersion == 1);
    REQUIRE(cfg.serverUrl == "http://example.com");
    REQUIRE(cfg.downloadDir == "sdmc:/romm_cache/switch");
    REQUIRE(cfg.logLevel == "info");
}

TEST_CASE("config.json migrates legacy alias fields") {
    const std::string json = "{"
                             "\"serverUrl\":\"http://example.com\","
                             "\"download_path\":\"sdmc:/romm_cache/switch\","
                             "\"platform_id\":\"switch\","
                             "\"timeout_seconds\":42"
                             "}";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromJson(json, cfg, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(cfg.schemaVersion == 1);
    REQUIRE(cfg.serverUrl == "http://example.com");
    REQUIRE(cfg.downloadDir == "sdmc:/romm_cache/switch");
    REQUIRE(cfg.platform == "switch");
    REQUIRE(cfg.httpTimeoutSeconds == 42);
}

TEST_CASE("config.json rejects unsupported schema version") {
    const std::string json = "{"
                             "\"schema_version\":999,"
                             "\"server_url\":\"http://example.com\","
                             "\"download_dir\":\"sdmc:/romm_cache/switch\""
                             "}";
    romm::Config cfg;
    std::string err;
    bool ok = testcfg::fromJson(json, cfg, err);
    REQUIRE_FALSE(ok);
    REQUIRE(err.find("Unsupported config schema_version") != std::string::npos);
}

TEST_CASE("HTTP timeout must be between 1 and 3600 seconds") {
    const std::string base = "server_url=https://good\ndownload_dir=sdmc:/romm_cache\n";
    for (const char* bad : {"0", "-5", "abc", "3601", "10s"}) {
        romm::Config cfg;
        std::string err;
        REQUIRE(testcfg::fromEnv(base + "http_timeout_seconds=" + bad + "\n", cfg, err));
        REQUIRE(cfg.httpTimeoutSeconds == 30); // default kept
    }
    romm::Config cfg;
    std::string err;
    REQUIRE(testcfg::fromEnv(base + "http_timeout_seconds=45\n", cfg, err));
    REQUIRE(cfg.httpTimeoutSeconds == 45);

    romm::Config jcfg;
    REQUIRE(testcfg::fromJson(
        R"({"server_url":"https://good","download_dir":"sdmc:/romm_cache","http_timeout_seconds":0})", jcfg, err));
    REQUIRE(jcfg.httpTimeoutSeconds == 30);
    REQUIRE(testcfg::fromJson(
        R"({"server_url":"https://good","download_dir":"sdmc:/romm_cache","http_timeout_seconds":12})", jcfg, err));
    REQUIRE(jcfg.httpTimeoutSeconds == 12);
}

namespace {

// A config folder with the given .env and config.json (either may be empty to leave it out).
struct ConfigDir {
    std::filesystem::path dir;

    ConfigDir(const std::string& env, const std::string& json) {
        dir = std::filesystem::temp_directory_path() / ("romm_cfg_migrate_" + std::to_string(std::random_device{}()));
        std::filesystem::create_directories(dir);
        if (!env.empty()) {
            std::ofstream(dir / ".env", std::ios::binary) << env;
        }
        if (!json.empty()) {
            std::ofstream(dir / "config.json", std::ios::binary) << json;
        }
    }

    ~ConfigDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    bool load(romm::Config& cfg, std::string& err) const {
        cfg = romm::Config{};
        return romm::loadConfig(cfg, err, nullptr, (dir / ".env").string(), (dir / "config.json").string());
    }

    bool has(const char* name) const { return std::filesystem::exists(dir / name); }
};

} // namespace

TEST_CASE("an old .env is folded into config.json once, and config.json keeps precedence") {
    ConfigDir d("SERVER_URL=http://env.example\nDOWNLOAD_DIR=sdmc:/env\nFAT32_SAFE=false\nHTTP_TIMEOUT_SECONDS=45\n",
                R"({"schema_version":1,"download_dir":"sdmc:/json"})");
    romm::Config cfg;
    std::string err;
    REQUIRE(d.load(cfg, err));
    REQUIRE(cfg.serverUrl == "http://env.example");
    REQUIRE(cfg.downloadDir == "sdmc:/json");
    REQUIRE_FALSE(cfg.fat32Safe);
    REQUIRE(cfg.httpTimeoutSeconds == 45);
    REQUIRE_FALSE(d.has(".env"));
    REQUIRE(d.has(".env.migrated"));
    REQUIRE(d.has("config.json.bak"));

    // The next launch reads config.json alone and gets the same settings.
    romm::Config again;
    REQUIRE(d.load(again, err));
    REQUIRE(again.serverUrl == "http://env.example");
    REQUIRE(again.downloadDir == "sdmc:/json");
    REQUIRE(again.httpTimeoutSeconds == 45);
}

TEST_CASE("a .env alone becomes config.json") {
    ConfigDir d("SERVER_URL=http://only.example\nDOWNLOAD_DIR=sdmc:/roms\n", "");
    romm::Config cfg;
    std::string err;
    REQUIRE(d.load(cfg, err));
    REQUIRE(cfg.serverUrl == "http://only.example");
    REQUIRE(d.has("config.json"));
    REQUIRE_FALSE(d.has("config.json.bak"));
    REQUIRE(d.has(".env.migrated"));
}

TEST_CASE("an older config.json's key names still override the .env after conversion") {
    ConfigDir d("SERVER_URL=http://env.example\nDOWNLOAD_DIR=sdmc:/env\n", R"({"SERVER_URL":"http://json.example"})");
    romm::Config cfg;
    std::string err;
    REQUIRE(d.load(cfg, err));
    REQUIRE(cfg.serverUrl == "http://json.example");
    REQUIRE(cfg.downloadDir == "sdmc:/env");
}

TEST_CASE("a broken config.json leaves the .env in place") {
    ConfigDir d("SERVER_URL=http://env.example\nDOWNLOAD_DIR=sdmc:/env\n", "{not json");
    romm::Config cfg;
    std::string err;
    d.load(cfg, err);
    REQUIRE(d.has(".env"));
    REQUIRE_FALSE(d.has(".env.migrated"));
    REQUIRE(cfg.serverUrl == "http://env.example"); // still read the old way
}
