#include "catch.hpp"
#include "romm/errors.hpp"

TEST_CASE("classifyError maps auth and HTTP status") {
    romm::ErrorInfo info = romm::classifyError("HTTP 401 Unauthorized", romm::ErrorCategory::Network);
    REQUIRE(info.category == romm::ErrorCategory::Auth);
    REQUIRE(info.code == romm::ErrorCode::HttpUnauthorized);
    REQUIRE(info.httpStatus == 401);
    REQUIRE_FALSE(info.retryable);
    REQUIRE_FALSE(info.userMessage.empty());
}

TEST_CASE("errorForHttpStatus types the status without parsing any text") {
    REQUIRE(romm::errorForHttpStatus(401, "x").code == romm::ErrorCode::HttpUnauthorized);
    REQUIRE(romm::errorForHttpStatus(403, "x").category == romm::ErrorCategory::Auth);
    REQUIRE(romm::errorForHttpStatus(404, "x").code == romm::ErrorCode::HttpNotFound);
    REQUIRE(romm::errorForHttpStatus(503, "x").retryable);
    REQUIRE(romm::errorForHttpStatus(429, "x").retryable);
    REQUIRE_FALSE(romm::errorForHttpStatus(400, "x").retryable);
    REQUIRE(romm::errorForHttpStatus(500, "not supported").httpStatus == 500);
}

TEST_CASE("classifyError maps missing required config") {
    romm::ErrorInfo info =
        romm::classifyError("Config missing server_url or download_dir.", romm::ErrorCategory::Config);
    REQUIRE(info.category == romm::ErrorCategory::Config);
    REQUIRE(info.code == romm::ErrorCode::MissingRequiredField);
    REQUIRE_FALSE(info.retryable);
}

TEST_CASE("classifyError maps unsupported config schema version") {
    romm::ErrorInfo info =
        romm::classifyError("Unsupported config schema_version 999; max supported is 1.", romm::ErrorCategory::Config);
    REQUIRE(info.category == romm::ErrorCategory::Config);
    REQUIRE(info.code == romm::ErrorCode::ConfigUnsupported);
    REQUIRE_FALSE(info.retryable);
}

TEST_CASE("classifyError maps free-space failures") {
    romm::ErrorInfo info =
        romm::classifyError("Not enough free space (need 100 bytes + margin, have 1)", romm::ErrorCategory::Filesystem);
    REQUIRE(info.category == romm::ErrorCategory::Filesystem);
    REQUIRE(info.code == romm::ErrorCode::InvalidData);
    REQUIRE_FALSE(info.retryable);
}
