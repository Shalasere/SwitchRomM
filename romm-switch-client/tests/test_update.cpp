#include "catch.hpp"

#include "romm/update.hpp"

TEST_CASE("Version compare", "[update]") {
    REQUIRE(romm::compareVersions("0.2.6", "0.2.6") == 0);
    REQUIRE(romm::compareVersions("v0.2.6", "0.2.6") == 0);
    REQUIRE(romm::compareVersions("0.2.7", "0.2.6") > 0);
    REQUIRE(romm::compareVersions("0.10.0", "0.2.99") > 0);
    REQUIRE(romm::compareVersions("0.2.6-alpha.1", "0.2.6") == 0); // suffix ignored for now
    REQUIRE(romm::compareVersions("1", "1.0.0") == 0);
}

TEST_CASE("Parse GitHub latest release JSON and pick NRO", "[update]") {
    const std::string json = R"JSON(
{
  "tag_name": "v0.2.7",
  "name": "Release v0.2.7",
  "html_url": "https://github.com/Shalasere/SwitchRomM/releases/tag/v0.2.7",
  "published_at": "2026-02-15T00:00:00Z",
  "assets": [
    { "name": "something.txt", "browser_download_url": "https://example.com/a.txt", "size": 10 },
    { "name": "romm-switch-client.nro", "browser_download_url": "https://example.com/romm-switch-client.nro", "size": 1234 }
  ]
}
)JSON";

    romm::GitHubRelease rel;
    std::string err;
    REQUIRE(romm::parseGitHubLatestReleaseJson(json, rel, err));
    REQUIRE(rel.tagName == "v0.2.7");
    REQUIRE(!rel.assets.empty());

    romm::GitHubAsset asset;
    REQUIRE(romm::pickReleaseNroAsset(rel, asset, err, "romm-switch-client.nro"));
    REQUIRE(asset.name == "romm-switch-client.nro");
    REQUIRE(asset.downloadUrl.find(".nro") != std::string::npos);
    REQUIRE(asset.sizeBytes == 1234);
}

TEST_CASE("GitHub asset digests are parsed as SHA-256 hex", "[update]") {
    const std::string hex = "B8A4F6922CFE55F586FE54FD90DF2BB646912B6D4C54E881D082E0F191ADF47D";
    REQUIRE(romm::sha256FromGitHubDigest("sha256:" + hex) ==
            "b8a4f6922cfe55f586fe54fd90df2bb646912b6d4c54e881d082e0f191adf47d");
    REQUIRE(romm::sha256FromGitHubDigest("").empty());
    REQUIRE(romm::sha256FromGitHubDigest("sha512:" + hex).empty());
    REQUIRE(romm::sha256FromGitHubDigest("sha256:" + hex.substr(1)).empty());
    REQUIRE(romm::sha256FromGitHubDigest("sha256:" + hex.substr(1) + "g").empty());

    const std::string json = R"({"tag_name":"v0.3.0","assets":[)"
                             R"({"name":"romm-switch-client.nro","browser_download_url":"https://example/a.nro",)"
                             R"("size":10,"digest":"sha256:)" +
                             hex +
                             R"("},)"
                             R"({"name":"old.nro","browser_download_url":"https://example/b.nro","size":10}]})";
    romm::GitHubRelease rel;
    std::string err;
    REQUIRE(romm::parseGitHubLatestReleaseJson(json, rel, err));
    REQUIRE(rel.assets.size() == 2);
    REQUIRE(rel.assets[0].sha256.size() == 64);
    REQUIRE(rel.assets[1].sha256.empty());
}

TEST_CASE("Update assets must be this app's file on github.com over https") {
    romm::GitHubRelease rel;
    romm::GitHubAsset other;
    other.name = "some-other-homebrew.nro";
    other.downloadUrl = "https://github.com/x/y/releases/download/v1/some-other-homebrew.nro";
    rel.assets.push_back(other);
    romm::GitHubAsset asset;
    std::string err;
    REQUIRE_FALSE(romm::pickReleaseNroAsset(rel, asset, err, "romm-switch-client.nro"));

    REQUIRE(romm::isGitHubReleaseAssetUrl(
        "https://github.com/Shalasere/SwitchRomM/releases/download/v0.3.1/romm-switch-client.nro"));
    REQUIRE_FALSE(romm::isGitHubReleaseAssetUrl("http://github.com/a/b/releases/download/v1/x.nro"));
    REQUIRE_FALSE(romm::isGitHubReleaseAssetUrl("http://evil.example:8080/payload"));
    REQUIRE_FALSE(romm::isGitHubReleaseAssetUrl("https://github.com.evil.example/a/releases/download/x"));
    REQUIRE_FALSE(romm::isGitHubReleaseAssetUrl("https://github.com@evil.example/releases/download/x"));

    const std::string hex(64, 'a');
    REQUIRE(romm::sha256FromGitHubDigest("SHA256:" + hex) == hex);
}
