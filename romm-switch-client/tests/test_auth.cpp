#include "catch.hpp"
#include "romm/auth.hpp"

TEST_CASE("Bearer auth takes precedence and Basic remains supported") {
    romm::Config cfg;
    REQUIRE(romm::authorizationHeader(cfg).empty());
    cfg.username = "user";
    cfg.password = "pass";
    REQUIRE(romm::authorizationHeader(cfg) == "Basic dXNlcjpwYXNz");
    cfg.apiToken = "rmm_test_token";
    REQUIRE(romm::authorizationHeader(cfg) == "Bearer rmm_test_token");
}

TEST_CASE("Credentials are only attached to the configured RomM origin") {
    romm::Config cfg;
    cfg.serverUrl = "https://ROMM.example";
    cfg.apiToken = "secret";
    REQUIRE(romm::authorizationForUrl(cfg, "https://romm.example:443/api/roms") == "Bearer secret");
    REQUIRE(romm::authorizationForUrl(cfg, "https://cdn.example/file").empty());
    REQUIRE(romm::authorizationForUrl(cfg, "http://romm.example/file").empty());
    REQUIRE(romm::authorizationForUrl(cfg, "https://romm.example:444/file").empty());
    REQUIRE(romm::authorizationForUrl(cfg, "/file").empty());
    REQUIRE(romm::authorizationForUrl(cfg, "https://romm.example.evil/file").empty());
}
