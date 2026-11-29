#include "catch.hpp"
#include "api_test_hooks.hpp"
#include "romm/api.hpp"
#include "romm/http_common.hpp"

TEST_CASE("parseHttpResponseHeaders preserves explicit zero Content-Length") {
    const std::string headers = "HTTP/1.1 200 OK\r\n"
                                "Content-Length: 0\r\n"
                                "Connection: keep-alive";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(parsed.hasContentLength);
    REQUIRE(parsed.contentLength == 0);
}

TEST_CASE("parseHttpResponseHeaders rejects conflicting Content-Length headers") {
    const std::string headers = "HTTP/1.1 200 OK\r\n"
                                "Content-Length: 10\r\n"
                                "Content-Length: 11";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE_FALSE(ok);
    REQUIRE(err == "Conflicting Content-Length headers");
}

TEST_CASE("parseHttpResponseHeaders parses Content-Range span and total") {
    const std::string headers = "HTTP/1.1 206 Partial Content\r\n"
                                "Content-Range: bytes 5-9/20\r\n"
                                "Content-Length: 5";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(parsed.hasContentRange);
    REQUIRE(parsed.contentRangeStart == 5);
    REQUIRE(parsed.contentRangeEnd == 9);
    REQUIRE(parsed.hasContentRangeTotal);
    REQUIRE(parsed.contentRangeTotal == 20);
}

TEST_CASE("parseHttpResponseHeaders parses Content-Range with wildcard total") {
    const std::string headers = "HTTP/1.1 206 Partial Content\r\n"
                                "Content-Range: bytes 10-19/*\r\n"
                                "Content-Length: 10";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(parsed.hasContentRange);
    REQUIRE(parsed.contentRangeStart == 10);
    REQUIRE(parsed.contentRangeEnd == 19);
    REQUIRE_FALSE(parsed.hasContentRangeTotal);
}

TEST_CASE("parseHttpResponseHeaders parses Location") {
    const std::string headers = "HTTP/1.1 302 Found\r\n"
                                "Connection: close\r\n"
                                "Location: https://example.com/new";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(parsed.location == "https://example.com/new");
}

TEST_CASE("parseHttpResponseHeaders keeps the ETag and Last-Modified validators") {
    romm::ParsedHttpResponse out;
    std::string err;
    REQUIRE(romm::parseHttpResponseHeaders("HTTP/1.1 206 Partial Content\r\n"
                                           "ETag: \"6a2c8c2c-5ded1aa\"\r\n"
                                           "Last-Modified: Fri, 12 Jun 2026 22:46:04 GMT\r\n"
                                           "Content-Range: bytes 0-0/98488746",
                                           out, err));
    REQUIRE(out.etag == "\"6a2c8c2c-5ded1aa\"");
    REQUIRE(out.lastModified == "Fri, 12 Jun 2026 22:46:04 GMT");
}
