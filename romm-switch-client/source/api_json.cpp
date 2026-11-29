#include "romm/api_json.hpp"

#include "mini/json.hpp"
#include "romm/logger.hpp"
#include "romm/util.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

#ifdef UNIT_TEST
#include "romm/status.hpp"
#endif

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

std::string valueToken(const mini::Value& v) {
    switch (v.type) {
        case mini::Value::Type::String:
            return v.str;
        case mini::Value::Type::Number: {
            std::ostringstream oss;
            oss << std::setprecision(17) << v.number;
            return oss.str();
        }
        case mini::Value::Type::Bool:
            return v.boolean ? "1" : "0";
        case mini::Value::Type::Null:
            return "null";
        case mini::Value::Type::Array:
            return "array(" + std::to_string(v.array.size()) + ")";
        case mini::Value::Type::Object:
            return "object(" + std::to_string(v.object.size()) + ")";
    }
    return {};
}

// RomM ids are JSON numbers; print whole numbers without a fraction ("2", not "2.000000"),
// since they go back into API queries.
std::string valToString(const mini::Value& v) {
    if (v.type == mini::Value::Type::String) {
        return v.str;
    }
    if (v.type == mini::Value::Type::Number) {
        // JSON parsers commonly store integers as doubles; avoid "2.000000" IDs, which can break API queries.
        const double n = v.number;
        if (std::isfinite(n)) {
            const double r = std::round(n);
            if (std::fabs(n - r) < 1e-9 && std::fabs(r) <= 9e15) {
                return std::to_string(static_cast<int64_t>(r));
            }
        }
        // Fallback: preserve value with more precision than std::to_string (which rounds to 6 decimals).
        std::ostringstream oss;
        oss << std::setprecision(17) << n;
        return oss.str();
    }
    return {};
}

std::string previewText(const std::string& s, size_t maxlen = 64) {
    if (s.size() <= maxlen) {
        return s;
    }
    return s.substr(0, maxlen) + "...";
}

std::string stripLeadingSlash(std::string s) {
    while (!s.empty() && s.front() == '/') {
        s.erase(s.begin());
    }
    return s;
}

std::string toLowerAscii(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

// Percent-encode characters that are not safe in a URL, keeping its structure ('/', ':', '?',
// '&', '=') and anything already percent-encoded.
std::string encodeUrlPath(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == ' ') {
            out += "%20";
            continue;
        }
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':' || c == '?' ||
            c == '&' || c == '=' || c == '%') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out.append(buf);
        }
    }
    return out;
}

// RomM returns server-relative paths ("/assets/..."); make them absolute and encoded.
std::string absolutizeUrl(const std::string& url, const std::string& serverUrl) {
    if (url.empty()) {
        return url;
    }
    if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
        return encodeUrlPath(url);
    }
    if (!serverUrl.empty() && url.front() == '/') {
        if (serverUrl.back() == '/') {
            return encodeUrlPath(serverUrl.substr(0, serverUrl.size() - 1) + url);
        }
        return encodeUrlPath(serverUrl + url);
    }
    return encodeUrlPath(url);
}

// The small cover, or failing that cover_url or assets.cover. Leaves `coverUrl` alone if none.
void readCoverUrl(const mini::Object& o, const std::string& serverUrl, std::string& coverUrl) {
    if (auto it = o.find("path_cover_small"); it != o.end() && it->second.type == mini::Value::Type::String) {
        coverUrl = absolutizeUrl(it->second.str, serverUrl);
    } else if (auto it1 = o.find("cover_url"); it1 != o.end() && it1->second.type == mini::Value::Type::String) {
        coverUrl = absolutizeUrl(it1->second.str, serverUrl);
    } else if (auto it2 = o.find("assets"); it2 != o.end() && it2->second.type == mini::Value::Type::Object) {
        auto cov = it2->second.object.find("cover");
        if (cov != it2->second.object.end() && cov->second.type == mini::Value::Type::String) {
            coverUrl = absolutizeUrl(cov->second.str, serverUrl);
        }
    }
}

const std::string* stringField(const mini::Object& o, const char* key) {
    auto it = o.find(key);
    return (it != o.end() && it->second.type == mini::Value::Type::String) ? &it->second.str : nullptr;
}

// --- DetailedRom files[] ---

std::string fileNameOf(const mini::Object& fo) {
    for (const char* key : {"file_name", "name", "full_path"}) {
        if (const std::string* value = stringField(fo, key)) {
            return stripLeadingSlash(*value);
        }
    }
    return std::string();
}

std::string fileIdOf(const mini::Object& fo) {
    auto it = fo.find("id");
    if (it == fo.end()) {
        return std::string();
    }
    if (it->second.type == mini::Value::Type::Number) {
        return std::to_string(static_cast<uint64_t>(it->second.number));
    }
    return it->second.type == mini::Value::Type::String ? it->second.str : std::string();
}

uint64_t fileSizeOf(const mini::Object& fo) {
    if (auto sz = fo.find("file_size_bytes"); sz != fo.end() && sz->second.type == mini::Value::Type::Number) {
        return static_cast<uint64_t>(sz->second.number);
    }
    if (auto sz = fo.find("size_bytes"); sz != fo.end() && sz->second.type == mini::Value::Type::Number) {
        return static_cast<uint64_t>(sz->second.number);
    }
    if (auto sz = fo.find("size"); sz != fo.end()) {
        if (sz->second.type == mini::Value::Type::Number) {
            return static_cast<uint64_t>(sz->second.number);
        }
        if (sz->second.type == mini::Value::Type::String) {
            return std::strtoull(sz->second.str.c_str(), nullptr, 10);
        }
    }
    return 0;
}

// RomM 5.4 gives each file's library path (full_path, or file_path + file_name) and the ROM's
// own full_path. When the ROM is a folder, a file's path inside it is that prefix stripped;
// a single-file ROM's full_path is the file itself, so the file name is used as-is.
class RomFolder {
public:
    explicit RomFolder(const mini::Object& rom) {
        if (const std::string* path = stringField(rom, "full_path")) {
            dir_ = stripLeadingSlash(*path);
            while (!dir_.empty() && dir_.back() == '/') {
                dir_.pop_back();
            }
        }
    }

    std::string pathInRom(const std::string& libraryPath, const std::string& name) const {
        const std::string full = stripLeadingSlash(libraryPath);
        if (!dir_.empty() && full.size() > dir_.size() + 1 && full.compare(0, dir_.size(), dir_) == 0 &&
            full[dir_.size()] == '/') {
            return stripLeadingSlash(full.substr(dir_.size() + 1));
        }
        return name;
    }

private:
    std::string dir_;
};

// Where the file goes inside the ROM's download folder.
std::string relativePathOf(const mini::Object& fo, const std::string& name, const RomFolder& folder) {
    if (const std::string* path = stringField(fo, "path")) {
        return stripLeadingSlash(*path); // fixture servers and older RomM releases
    }
    if (const std::string* full = stringField(fo, "full_path")) {
        return folder.pathInRom(*full, name);
    }
    if (const std::string* dir = stringField(fo, "file_path"); dir && !name.empty()) {
        return folder.pathInRom(*dir + "/" + name, name);
    }
    return std::string();
}

bool flaggedMissingOnServer(const mini::Object& fo) {
    auto m = fo.find("missing_from_fs");
    return m != fo.end() && m->second.type == mini::Value::Type::Bool && m->second.boolean;
}

// e.g. "disc1.iso" and 2 more files are missing on the server; rescan the library in RomM
std::string missingFilesMessage(const std::string& firstName, size_t count) {
    std::string msg = "\"" + firstName + "\"";
    if (count > 1) {
        msg += " and " + std::to_string(count - 1) + " more file" + (count > 2 ? "s" : "");
    }
    return msg + (count > 1 ? " are" : " is") + " missing on the server; rescan the library in RomM";
}

// The single file treated as "the ROM" when no bundle applies: the largest .xci/.nsp if there
// is one, otherwise the largest file.
bool isPreferredFile(const std::string& fileName) {
    const std::string lower = toLowerAscii(fileName);
    return lower.size() >= 4 && (lower.rfind(".xci") != std::string::npos || lower.rfind(".nsp") != std::string::npos);
}

struct PrimaryFile {
    std::string name;
    std::string id;
    std::string url;
    uint64_t size{0};

    void consider(const RomFile& file) {
        const bool preferred = isPreferredFile(file.name);
        const bool currentPreferred = !name.empty() && isPreferredFile(name);
        const bool better = preferred ? (!currentPreferred || file.sizeBytes > size)
                                      : (name.empty() || (!currentPreferred && file.sizeBytes > size));
        if (better) {
            name = file.name;
            id = file.id;
            size = file.sizeBytes;
            url = file.url;
        }
    }
};

} // namespace

void setApiError(std::string& outError, ErrorInfo* outInfo, const std::string& detail, ErrorCategory hint) {
    outError = detail;
    if (outInfo) {
        *outInfo = classifyError(detail, hint);
    }
}

bool parseIdentifiersDigestBody(const std::string& body, std::string& outDigest, std::string& err) {
    mini::Array arr;
    mini::Object obj;
    std::vector<std::string> tokens;
    auto addToken = [&](const std::string& t) {
        if (!t.empty() && tokens.size() < kMaxDigestItems) {
            tokens.push_back(t);
        }
    };

    if (mini::parse(body, arr)) {
        for (const auto& v : arr) {
            if (v.type == mini::Value::Type::Object) {
                const auto& o = v.object;
                std::string id;
                std::array<const char*, 7> idKeys{"id", "rom_id", "platform_id", "slug", "name", "value", "key"};
                for (const char* k : idKeys) {
                    auto it = o.find(k);
                    if (it != o.end()) {
                        id = valueToken(it->second);
                        if (!id.empty()) {
                            break;
                        }
                    }
                }
                std::string ver;
                std::array<const char*, 8> verKeys{"updated_at", "modified_at", "mtime", "timestamp",
                                                   "version",    "checksum",    "hash",  "etag"};
                for (const char* k : verKeys) {
                    auto it = o.find(k);
                    if (it != o.end()) {
                        ver = valueToken(it->second);
                        if (!ver.empty()) {
                            break;
                        }
                    }
                }
                if (!id.empty() || !ver.empty()) {
                    addToken(id + "|" + ver);
                } else {
                    std::vector<std::string> kv;
                    kv.reserve(o.size());
                    for (const auto& kvp : o) {
                        kv.push_back(kvp.first + "=" + valueToken(kvp.second));
                    }
                    addToken(stableDigest(kv));
                }
            } else {
                addToken(valueToken(v));
            }
        }
        outDigest = stableDigest(tokens);
        return true;
    }

    if (!mini::parse(body, obj)) {
        err = "Failed to parse identifiers JSON";
        return false;
    }

    auto collectArray = [&](const char* key) -> bool {
        auto it = obj.find(key);
        if (it == obj.end() || it->second.type != mini::Value::Type::Array) {
            return false;
        }
        for (const auto& v : it->second.array) {
            addToken(valueToken(v));
        }
        return true;
    };

    if (collectArray("items") || collectArray("identifiers") || collectArray("results") || collectArray("ids")) {
        outDigest = stableDigest(tokens);
        return true;
    }

    for (const auto& kv : obj) {
        addToken(kv.first + "=" + valueToken(kv.second));
    }
    outDigest = stableDigest(tokens);
    return true;
}

bool parsePlatforms(const std::string& body, std::vector<Platform>& platforms, std::string& err) {
    mini::Array arr;
    mini::Object obj;
    if (!mini::parse(body, arr)) {
        if (mini::parse(body, obj)) {
            auto it = obj.find("items");
            if (it != obj.end() && it->second.type == mini::Value::Type::Array) {
                arr = it->second.array;
            } else {
                err = "Platforms JSON missing items array";
                return false;
            }
        } else {
            err = "Failed to parse platforms JSON";
            return false;
        }
    }

    platforms.clear();
    for (auto& v : arr) {
        if (v.type != mini::Value::Type::Object) {
            continue;
        }
        auto& o = v.object;
        Platform p;
        if (auto it = o.find("id"); it != o.end()) {
            p.id = valToString(it->second);
        }
        if (auto it = o.find("display_name"); it != o.end() && it->second.type == mini::Value::Type::String) {
            p.name = it->second.str;
        } else if (auto itn = o.find("name"); itn != o.end() && itn->second.type == mini::Value::Type::String) {
            p.name = itn->second.str;
        }
        if (auto it = o.find("slug"); it != o.end() && it->second.type == mini::Value::Type::String) {
            p.slug = it->second.str;
        }
        if (auto it = o.find("rom_count"); it != o.end() && it->second.type == mini::Value::Type::Number) {
            p.romCount = static_cast<int>(it->second.number);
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
    mini::Array arr;
    mini::Object obj;
    if (!mini::parse(body, arr)) {
        if (mini::parse(body, obj)) {
            auto setTotalIfNumber = [&](const char* key) {
                auto it = obj.find(key);
                if (it != obj.end() && it->second.type == mini::Value::Type::Number) {
                    if (it->second.number >= 0) {
                        out.total = static_cast<size_t>(it->second.number);
                        out.totalKnown = true;
                    }
                }
            };
            setTotalIfNumber("total");
            setTotalIfNumber("count");
            setTotalIfNumber("num_results");
            setTotalIfNumber("total_count");
            auto adoptArray = [&](const char* key) -> bool {
                auto it = obj.find(key);
                if (it != obj.end() && it->second.type == mini::Value::Type::Array) {
                    arr = it->second.array;
                    return true;
                }
                return false;
            };
            if (!adoptArray("items") && !adoptArray("results") && !adoptArray("roms")) {
                err = "Games JSON missing items array";
                return false;
            }
        } else {
            err = "Failed to parse games JSON";
            return false;
        }
    }

    out.games.clear();
    for (auto& v : arr) {
        if (v.type != mini::Value::Type::Object) {
            continue;
        }
        auto& o = v.object;
        Game g;

        if (auto it = o.find("id"); it != o.end()) {
            g.id = valToString(it->second);
        }

        if (auto it = o.find("name"); it != o.end() && it->second.type == mini::Value::Type::String) {
            g.title = it->second.str;
        }
        if (g.title.empty()) {
            auto it = o.find("title");
            if (it != o.end() && it->second.type == mini::Value::Type::String) {
                g.title = it->second.str;
            }
        }

        if (auto it = o.find("fs_size_bytes"); it != o.end() && it->second.type == mini::Value::Type::Number) {
            g.sizeBytes = static_cast<uint64_t>(it->second.number);
        }
        if (g.sizeBytes == 0) {
            auto it = o.find("fs_size");
            if (it != o.end() && it->second.type == mini::Value::Type::Number) {
                g.sizeBytes = static_cast<uint64_t>(it->second.number);
            }
        }

        if (auto it = o.find("fs_name"); it != o.end() && it->second.type == mini::Value::Type::String) {
            g.fsName = stripLeadingSlash(it->second.str);
        }

        if (auto it = o.find("platform_id"); it != o.end()) {
            g.platformId = valToString(it->second);
        }
        if (auto it = o.find("platform_slug"); it != o.end() && it->second.type == mini::Value::Type::String) {
            g.platformSlug = it->second.str;
        }
        if (auto it = o.find("platform"); it != o.end() && it->second.type == mini::Value::Type::Object) {
            const auto& po = it->second.object;
            if (g.platformId.empty()) {
                if (auto pid = po.find("id"); pid != po.end()) {
                    g.platformId = valToString(pid->second);
                }
            }
            if (g.platformSlug.empty()) {
                if (auto pslug = po.find("slug");
                    pslug != po.end() && pslug->second.type == mini::Value::Type::String) {
                    g.platformSlug = pslug->second.str;
                }
            }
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

bool parseDetailedRom(const Config& cfg, const std::string& body, Game& g, std::string& outError, ErrorInfo* outInfo) {
    mini::Object obj;
    if (!mini::parse(body, obj)) {
        setApiError(outError, outInfo, "Failed to parse DetailedRom JSON", ErrorCategory::Parse);
        return false;
    }
    readCoverUrl(obj, cfg.serverUrl, g.coverUrl);

    auto itf = obj.find("files");
    if (itf == obj.end() || itf->second.type != mini::Value::Type::Array) {
        setApiError(outError, outInfo, "DetailedRom has no files array", ErrorCategory::Data);
        return false;
    }

    const RomFolder folder(obj);
    g.files.clear();
    PrimaryFile primary;
    size_t missingGameFiles = 0;
    std::string firstMissingName;
    for (const auto& f : itf->second.array) {
        if (f.type != mini::Value::Type::Object) {
            continue;
        }
        const auto& fo = f.object;
        RomFile file;
        file.name = fileNameOf(fo);
        file.id = fileIdOf(fo);
        file.sizeBytes = fileSizeOf(fo);
        file.path = relativePathOf(fo, file.name, folder);
        if (const std::string* category = stringField(fo, "category")) {
            file.category = *category;
        }

        // RomM keeps a file's record after it disappears from its library and flags it; requesting it
        // would only earn a 404, so leave it out and report it if it is part of the game itself.
        if (flaggedMissingOnServer(fo)) {
            logInfo("Skipping file missing on the server: " + (file.path.empty() ? file.name : file.path), "API");
            const std::string category = toLowerAscii(file.category);
            if ((category.empty() || category == "game") && missingGameFiles++ == 0) {
                firstMissingName = file.name.empty() ? file.path : file.name;
            }
            continue;
        }

        const std::string* downloadUrl = stringField(fo, "download_url");
        file.url = absolutizeUrl(downloadUrl ? *downloadUrl : std::string(), cfg.serverUrl);
        if (file.url.empty() && !file.id.empty() && !file.name.empty()) {
            file.url =
                absolutizeUrl("/api/roms/" + util::urlEncode(file.id) + "/files/content/" + util::urlEncode(file.name),
                              cfg.serverUrl);
        }
        if (file.name.empty() || file.id.empty() || file.sizeBytes == 0 || file.url.empty()) {
            logInfo("Skipping file with missing fields (name/id/size/url) in files[]", "API");
            continue;
        }
        g.files.push_back(file);
        primary.consider(file);
        logDebug("files[] entry: name=" + file.name + " id=" + file.id + " size=" + std::to_string(file.sizeBytes),
                 "API");
    }

    if (missingGameFiles > 0) {
        // Downloading the rest would leave an incomplete game that looks finished on disk.
        setApiError(outError, outInfo, missingFilesMessage(firstMissingName, missingGameFiles), ErrorCategory::Data);
        return false;
    }
    if (g.files.empty()) {
        setApiError(outError, outInfo, "No valid files for ROM.", ErrorCategory::Data);
        return false;
    }
    if (!primary.id.empty()) {
        g.fsName = primary.name;
        g.fileId = primary.id;
        g.sizeBytes = primary.size;
        g.downloadUrl = primary.url;
        logInfo("Primary file via files[] id=" + primary.id + " name=" + primary.name +
                    " size=" + std::to_string(primary.size) + " for " + g.title,
                "API");
    } else {
        logInfo("No preferred (.xci/.nsp) file found; bundle selection will use full files list.", "API");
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
    Status st;
    bool ok = parsePlatforms(body, st.platforms, err);
    outPlatforms = st.platforms;
    return ok;
}

bool parseIdentifiersDigestTest(const std::string& body, std::string& outDigest, std::string& err) {
    return parseIdentifiersDigestBody(body, outDigest, err);
}
#endif

#ifdef UNIT_TEST
bool parseDetailedRomTest(const Config& cfg, const std::string& body, Game& g, std::string& err) {
    return parseDetailedRom(cfg, body, g, err, nullptr);
}
#endif

} // namespace romm
