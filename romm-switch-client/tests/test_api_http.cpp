#include "catch.hpp"
#include "api_test_hooks.hpp"
#include "romm/api.hpp"
#include "romm/http_common.hpp"

TEST_CASE("httpRequestStreamMock parses status and headers") {
    const std::string raw = "HTTP/1.1 206 Partial Content\r\n"
                            "Content-Length: 5\r\n"
                            "X-Test: ok\r\n"
                            "\r\n"
                            "hello";

    romm::HttpResponse resp;
    size_t total = 0;
    std::string err;
    bool ok = romm::httpRequestStreamMock(
        raw, resp,
        [&](const char* /*data*/, size_t len) {
            total += len;
            return true;
        },
        err);

    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(resp.statusCode == 206);
    REQUIRE(resp.statusText == "Partial Content");
    REQUIRE(total == 5);
}

TEST_CASE("httpRequestStreamMock rejects chunked transfer") {
    const std::string raw = "HTTP/1.1 200 OK\r\n"
                            "Transfer-Encoding: chunked\r\n"
                            "\r\n"
                            "4\r\nTest\r\n0\r\n\r\n";

    romm::HttpResponse resp;
    std::string err;
    bool ok = romm::httpRequestStreamMock(
        raw, resp,
        [&](const char* /*data*/, size_t len) {
            (void)len;
            return true;
        },
        err);

    REQUIRE_FALSE(ok);
    REQUIRE_FALSE(err.empty());
}

TEST_CASE("httpRequestStreamMock detects short read against Content-Length") {
    const std::string raw = "HTTP/1.1 200 OK\r\n"
                            "Content-Length: 10\r\n"
                            "\r\n"
                            "short";

    romm::HttpResponse resp;
    std::string err;
    bool ok = romm::httpRequestStreamMock(raw, resp, [&](const char* /*data*/, size_t /*len*/) { return true; }, err);

    REQUIRE_FALSE(ok);
    REQUIRE(err == "Short read");
}

TEST_CASE("httpRequestStreamMock propagates sink abort") {
    const std::string raw = "HTTP/1.1 200 OK\r\n"
                            "Content-Length: 5\r\n"
                            "\r\n"
                            "hello";

    romm::HttpResponse resp;
    std::string err;
    bool ok = romm::httpRequestStreamMock(
        raw, resp,
        [&](const char* /*data*/, size_t /*len*/) {
            return false; // simulate sink abort (e.g., disk error)
        },
        err);

    REQUIRE_FALSE(ok);
    REQUIRE(err == "Sink aborted");
}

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

TEST_CASE("parseHttpResponseHeaders parses Connection close and Location") {
    const std::string headers = "HTTP/1.1 302 Found\r\n"
                                "Connection: close\r\n"
                                "Location: https://example.com/new";
    romm::ParsedHttpResponse parsed;
    std::string err;
    bool ok = romm::parseHttpResponseHeaders(headers, parsed, err);
    REQUIRE(ok);
    REQUIRE(err.empty());
    REQUIRE(parsed.connectionClose);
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

TEST_CASE("A plain-http request is followed to https only on the same server") {
    std::string target;
    const std::string from = "http://games.example.com/api/platforms";
    REQUIRE(romm::httpsUpgradeTarget("GET", from, 301, "https://games.example.com/api/platforms", target));
    REQUIRE(target == "https://games.example.com/api/platforms");
    REQUIRE(romm::httpsUpgradeTarget("HEAD", from, 308, "https://GAMES.example.com/x", target));
    REQUIRE(romm::httpsUpgradeTarget("POST", from, 307, "https://games.example.com/api/platforms", target));

    // Refused: another host, plain http, a non-default port, userinfo tricks, non-redirects, and a
    // POST that a 301/302 would turn into a GET.
    REQUIRE_FALSE(romm::httpsUpgradeTarget("GET", from, 301, "https://evil.example.com/api/platforms", target));
    REQUIRE_FALSE(romm::httpsUpgradeTarget("GET", from, 301, "http://games.example.com/api/platforms", target));
    REQUIRE_FALSE(romm::httpsUpgradeTarget("GET", from, 301, "https://games.example.com:8443/api", target));
    REQUIRE_FALSE(romm::httpsUpgradeTarget("GET", from, 301, "https://games.example.com@evil.com/", target));
    REQUIRE_FALSE(romm::httpsUpgradeTarget("GET", from, 200, "https://games.example.com/api", target));
    REQUIRE_FALSE(romm::httpsUpgradeTarget("POST", from, 301, "https://games.example.com/api", target));
    REQUIRE_FALSE(
        romm::httpsUpgradeTarget("GET", "https://games.example.com/a", 301, "https://games.example.com/b", target));
}
