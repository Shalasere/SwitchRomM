#include "romm/http_common.hpp"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <sstream>

namespace romm {

namespace {

std::string trimBlanks(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    return s;
}

std::string toLower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

// A whole decimal number (trailing spaces allowed). Uses strtoull, so a leading sign or
// whitespace is accepted exactly as before.
bool parseDecimal(const std::string& text, uint64_t& out) {
    errno = 0;
    char* end = nullptr;
    out = static_cast<uint64_t>(std::strtoull(text.c_str(), &end, 10));
    while (end && *end == ' ') {
        ++end;
    }
    return errno != ERANGE && end != text.c_str() && (!end || *end == '\0');
}

// "Content-Range: bytes <start>-<end>/<total|*>". Malformed parts are ignored, not errors.
void parseContentRange(const std::string& value, ParsedHttpResponse& out) {
    std::string range = value;
    const auto bytesPos = range.find("bytes");
    if (bytesPos != std::string::npos) {
        range = range.substr(bytesPos + 5);
    }
    range = trimBlanks(range);
    const auto dash = range.find('-');
    const auto slash = range.find('/');
    if (dash != std::string::npos && slash != std::string::npos && dash < slash) {
        uint64_t start = 0;
        uint64_t end = 0;
        const bool startOk = parseDecimal(trimBlanks(range.substr(0, dash)), start);
        const bool endOk = parseDecimal(trimBlanks(range.substr(dash + 1, slash - dash - 1)), end);
        if (startOk && endOk && end >= start) {
            out.hasContentRange = true;
            out.contentRangeStart = start;
            out.contentRangeEnd = end;
        }
    }
    if (slash != std::string::npos && slash + 1 < range.size()) {
        const std::string totalText = trimBlanks(range.substr(slash + 1));
        uint64_t total = 0;
        if (!totalText.empty() && totalText != "*" && parseDecimal(totalText, total)) {
            out.hasContentRangeTotal = true;
            out.contentRangeTotal = total;
        }
    }
}

bool parseStatusLine(const std::string& headerBlock, ParsedHttpResponse& out, std::string& err) {
    const auto firstCrLf = headerBlock.find("\r\n");
    if (firstCrLf == std::string::npos) {
        err = "Malformed HTTP response (no status line CRLF)";
        return false;
    }
    std::string statusLine = headerBlock.substr(0, firstCrLf);
    if (!statusLine.empty() && statusLine.back() == '\r') {
        statusLine.pop_back();
    }
    std::istringstream sl(statusLine);
    std::string httpVersion;
    sl >> httpVersion >> out.statusCode;
    if (httpVersion.rfind("HTTP/", 0) != 0 || out.statusCode < 100 || out.statusCode > 999) {
        err = "Malformed HTTP status line";
        return false;
    }
    std::getline(sl, out.statusText);
    if (!out.statusText.empty() && out.statusText.front() == ' ') {
        out.statusText.erase(out.statusText.begin());
    }
    return true;
}

} // namespace

bool parseHttpResponseHeaders(const std::string& headerBlock, ParsedHttpResponse& out, std::string& err) {
    out = ParsedHttpResponse{};
    if (!parseStatusLine(headerBlock, out, err)) {
        return false;
    }

    std::istringstream lines(headerBlock);
    std::string line;
    std::getline(lines, line); // the status line
    std::ostringstream raw;    // headers re-joined with CRLF, for logs
    bool firstHeader = true;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (!firstHeader) {
            raw << "\r\n";
        }
        raw << line;
        firstHeader = false;

        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string key = toLower(line.substr(0, colon));
        const std::string value = trimBlanks(line.substr(colon + 1));
        const std::string valueLower = toLower(value);

        if (key == "content-length") {
            uint64_t length = 0;
            if (!parseDecimal(value, length)) {
                err = "Invalid Content-Length header";
                return false;
            }
            if (out.hasContentLength && length != out.contentLength) {
                err = "Conflicting Content-Length headers";
                return false;
            }
            out.hasContentLength = true;
            out.contentLength = length;
        } else if (key == "content-range") {
            parseContentRange(value, out);
        } else if (key == "transfer-encoding" && valueLower.find("chunked") != std::string::npos) {
            out.chunked = true;
        } else if (key == "accept-ranges" && valueLower.find("bytes") != std::string::npos) {
            out.acceptRanges = true;
        } else if (key == "connection" && valueLower.find("close") != std::string::npos) {
            out.connectionClose = true;
        } else if (key == "location") {
            out.location = value;
        } else if (key == "etag") {
            out.etag = value;
        } else if (key == "last-modified") {
            out.lastModified = value;
        }
    }
    out.headersRaw = raw.str();
    return true;
}

} // namespace romm
