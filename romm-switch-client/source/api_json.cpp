#include "romm/api_json.hpp"

#include "romm/logger.hpp"
#include "romm/server_url.hpp"
#include "romm/util.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <iomanip>
#include <sstream>

namespace romm {

namespace {

constexpr size_t kMaxDigestItems = 10000;

uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string hex64(uint64_t v) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << v;
    return oss.str();
}

std::string stableDigest(const std::vector<std::string>& tokens) {
    std::vector<std::string> sorted = tokens;
    std::sort(sorted.begin(), sorted.end());
    uint64_t h = 1469598103934665603ULL;
    for (const auto& t : sorted) {
        h ^= fnv1a64(t);
        h *= 1099511628211ULL;
    }
    return hex64(h);
}

// One value of an identifiers response, as text for the digest.
std::string valueToken(json::Value v) {
    if (v.isString() || v.isNumber()) {
        return v.text();
    }
    if (auto b = v.boolean()) {
        return *b ? "1" : "0";
    }
    if (v.isArray()) {
        return "array(" + std::to_string(v.size()) + ")";
    }
    if (v.isObject()) {
        return "object(" + std::to_string(v.size()) + ")";
    }
    return v ? "null" : std::string();
}

// The first of `keys` that gives a non-empty token.
template <size_t N>
std::string firstToken(json::Value o, const std::array<const char*, N>& keys) {
    for (const char* key : keys) {
        std::string token = valueToken(o[key]);
        if (!token.empty()) {
            return token;
        }
    }
    return std::string();
}

std::string previewText(const std::string& s, size_t maxlen = 64) {
    return s.size() <= maxlen ? s : s.substr(0, maxlen) + "...";
}

// A list response: a bare array, or an object holding the list under one of `keys`.
json::Value listIn(json::Value root, std::initializer_list<const char*> keys) {
    if (root.isArray()) {
        return root;
    }
    for (const char* key : keys) {
        if (root[key].isArray()) {
            return root[key];
        }
    }
    return json::Value();
}

} // namespace

void setApiError(std::string& outError, ErrorInfo* outInfo, const std::string& detail, ErrorCategory hint) {
    outError = detail;
    if (outInfo) {
        *outInfo = classifyError(detail, hint);
    }
}

void readCoverUrl(json::Value rom, const std::string& serverUrl, std::string& coverUrl) {
    for (json::Value cover : {rom["path_cover_small"], rom["cover_url"], rom["assets"]["cover"]}) {
        if (auto url = cover.string()) {
            coverUrl = absoluteServerUrl(*url, serverUrl);
            return;
        }
    }
}

bool parseIdentifiersDigestBody(const std::string& body, std::string& outDigest, std::string& err) {
    json::Document doc;
    if (!doc.parse(body) || !(doc.root().isArray() || doc.root().isObject())) {
        err = "Failed to parse identifiers JSON";
        return false;
    }
    const json::Value root = doc.root();
    std::vector<std::string> tokens;
    auto addToken = [&](const std::string& t) {
        if (!t.empty() && tokens.size() < kMaxDigestItems) {
            tokens.push_back(t);
        }
    };

    if (root.isArray()) {
        static const std::array<const char*, 7> kIdKeys{"id", "rom_id", "platform_id", "slug", "name", "value", "key"};
        static const std::array<const char*, 8> kVersionKeys{"updated_at", "modified_at", "mtime", "timestamp",
                                                             "version",    "checksum",    "hash",  "etag"};
        for (json::Value v : root.items()) {
            if (!v.isObject()) {
                addToken(valueToken(v));
                continue;
            }
            const std::string id = firstToken(v, kIdKeys);
            const std::string ver = firstToken(v, kVersionKeys);
            if (!id.empty() || !ver.empty()) {
                addToken(id + "|" + ver);
                continue;
            }
            std::vector<std::string> kv;
            for (auto [key, value] : v.members()) {
                kv.push_back(key + "=" + valueToken(value));
            }
            addToken(stableDigest(kv));
        }
        outDigest = stableDigest(tokens);
        return true;
    }

    const json::Value list = listIn(root, {"items", "identifiers", "results", "ids"});
    if (list) {
        for (json::Value v : list.items()) {
            addToken(valueToken(v));
        }
    } else {
        for (auto [key, value] : root.members()) {
            addToken(key + "=" + valueToken(value));
        }
    }
    outDigest = stableDigest(tokens);
    return true;
}

bool parsePlatforms(const std::string& body, std::vector<Platform>& platforms, std::string& err) {
    json::Document doc;
    if (!doc.parse(body) || !(doc.root().isArray() || doc.root().isObject())) {
        err = "Failed to parse platforms JSON";
        return false;
    }
    const json::Value list = listIn(doc.root(), {"items"});
    if (!list) {
        err = "Platforms JSON missing items array";
        return false;
    }

    platforms.clear();
    for (json::Value o : list.items()) {
        if (!o.isObject()) {
            continue;
        }
        Platform p;
        p.id = o["id"].text();
        p.name = o["display_name"].string().value_or(o["name"].stringOr());
        p.slug = o["slug"].stringOr();
        if (auto count = o["rom_count"].integer()) {
            p.romCount = static_cast<int>(*count);
        }
        if (!p.id.empty()) {
            platforms.push_back(p);
        }
    }
    return true;
}

bool parseGamesPayload(const std::string& body, const std::string& platformId, const std::string& serverUrl,
                       ParsedGamesPayload& out, std::string& err) {
    out = ParsedGamesPayload{};
    json::Document doc;
    if (!doc.parse(body) || !(doc.root().isArray() || doc.root().isObject())) {
        err = "Failed to parse games JSON";
        return false;
    }
    const json::Value root = doc.root();
    // The last of these that the server sends wins, as before.
    for (const char* key : {"total", "count", "num_results", "total_count"}) {
        if (auto total = root[key].integer(); total && *total >= 0) {
            out.total = static_cast<size_t>(*total);
            out.totalKnown = true;
        }
    }
    const json::Value list = listIn(root, {"items", "results", "roms"});
    if (!list) {
        err = "Games JSON missing items array";
        return false;
    }

    for (json::Value o : list.items()) {
        if (!o.isObject()) {
            continue;
        }
        Game g;
        g.id = o["id"].text();
        g.title = o["name"].stringOr();
        if (g.title.empty()) {
            g.title = o["title"].stringOr();
        }
        g.sizeBytes = o["fs_size_bytes"].unsignedOr0();
        if (g.sizeBytes == 0) {
            g.sizeBytes = o["fs_size"].unsignedOr0();
        }
        if (auto fsName = o["fs_name"].string()) {
            g.fsName = util::stripLeadingSlashes(*fsName);
        }
        g.platformId = o["platform_id"].text();
        g.platformSlug = o["platform_slug"].stringOr();
        const json::Value platform = o["platform"];
        if (g.platformId.empty()) {
            g.platformId = platform["id"].text();
        }
        if (g.platformSlug.empty()) {
            g.platformSlug = platform["slug"].stringOr();
        }
        readCoverUrl(o, serverUrl, g.coverUrl);
        // If the list API doesn't include per-ROM platform metadata, fall back to the selected platform.
        if (g.platformId.empty()) {
            g.platformId = platformId;
        }
        if (!g.id.empty()) {
            out.games.push_back(g);
        }
    }

    if (!out.totalKnown) {
        out.total = out.games.size();
    }

    if (!out.games.empty()) {
        std::string first = previewText(out.games[0].title);
        std::string second = out.games.size() > 1 ? previewText(out.games[1].title) : "";
        std::string third = out.games.size() > 2 ? previewText(out.games[2].title) : "";
        logLine("Parsed ROMs: " + std::to_string(out.games.size()) + " first=" + first);
        if (!second.empty()) {
            logLine(" second=" + second);
        }
        if (!third.empty()) {
            logLine(" third=" + third);
        }
    }

    return true;
}

#ifdef UNIT_TEST
bool parseGamesTest(const std::string& body, const std::string& platformId, const std::string& serverUrl,
                    std::vector<Game>& outGames, std::string& err) {
    ParsedGamesPayload parsed;
    bool ok = parseGamesPayload(body, platformId, serverUrl, parsed, err);
    outGames = std::move(parsed.games);
    return ok;
}

bool parsePlatformsTest(const std::string& body, std::vector<Platform>& outPlatforms, std::string& err) {
    return parsePlatforms(body, outPlatforms, err);
}

bool parseIdentifiersDigestTest(const std::string& body, std::string& outDigest, std::string& err) {
    return parseIdentifiersDigestBody(body, outDigest, err);
}
#endif

} // namespace romm
