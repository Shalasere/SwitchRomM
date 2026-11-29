#include "catch.hpp"
#include "romm/config.hpp"
#include "romm/download_storage.hpp"

TEST_CASE("Files are split into DBI-sized parts only when FAT32-safe splitting is on") {
    constexpr uint64_t kDbiPart = 0xFFFF0000ULL;
    romm::Config cfg;
    cfg.fat32Safe = true;
    REQUIRE(romm::partSizeFor(cfg, 8ULL << 30) == kDbiPart);
    cfg.fat32Safe = false;
    REQUIRE(romm::partSizeFor(cfg, 8ULL << 30) == 8ULL << 30);
}
