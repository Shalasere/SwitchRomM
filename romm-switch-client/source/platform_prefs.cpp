#include "romm/platform_prefs.hpp"
#include "romm/logger.hpp"

#include <fstream>
#include <algorithm>

#include "romm/json.hpp"

namespace romm {

static std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static std::string normalizeExt(const std::string& ext) {
    std::string e = toLower(ext);
    if (e.empty()) {
        return e;
    }
    if (e.front() != '.') {
        e.insert(e.begin(), '.');
    }
    return e;
}

PlatformPrefs defaultPlatformPrefs() {
    PlatformPrefs prefs;
    prefs.version = 1;
    prefs.defaultMode = "bundle_best";
    prefs.defaultIgnoreExt = {".nfo", ".txt", ".md", ".pdf", ".jpg", ".png", ".webp", ".db", ".xml", ".json", ".log"};
    prefs.bySlug["switch"] = PlatformPref{/*mode*/ "single_best",
                                          /*preferExt*/ {".xci", ".nsp"},
                                          /*ignoreExt*/ {},
                                          /*avoidNameTokens*/ {}};
    return prefs;
}

// Each string in a JSON array, passed through `normalize`.
template <typename Normalize>
static std::vector<std::string> stringList(json::Value array, Normalize normalize) {
    std::vector<std::string> out;
    for (json::Value item : array.items()) {
        if (auto s = item.string()) {
            out.push_back(normalize(*s));
        }
    }
    return out;
}

static bool parsePlatformPrefsJson(const std::string& body, PlatformPrefs& out, std::string& err) {
    json::Document doc;
    if (!doc.parse(body) || !doc.root().isObject()) {
        err = "Failed to parse platform prefs JSON";
        return false;
    }
    const json::Value obj = doc.root();
    PlatformPrefs prefs = defaultPlatformPrefs();
    if (auto version = obj["version"].integer()) {
        prefs.version = static_cast<int>(*version);
    }
    const json::Value defaults = obj["defaults"];
    if (defaults.isObject()) {
        prefs.defaultMode = defaults["mode"].stringOr(prefs.defaultMode);
        if (defaults["ignore_ext"].isArray()) {
            prefs.defaultIgnoreExt = stringList(defaults["ignore_ext"], normalizeExt);
        }
    }
    for (auto [slug, po] : obj["platforms"].members()) {
        if (!po.isObject()) {
            continue;
        }
        PlatformPref pp;
        pp.mode = po["mode"].stringOr(pp.mode);
        pp.preferExt = stringList(po["prefer_ext"], normalizeExt);
        pp.ignoreExt = stringList(po["ignore_ext"], normalizeExt);
        pp.avoidNameTokens = stringList(po["avoid_name_tokens"], toLower);
        prefs.bySlug[toLower(slug)] = pp;
    }
    out = std::move(prefs);
    return true;
}

static bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f.good()) {
        return false;
    }
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    out.swap(data);
    return true;
}

bool loadPlatformPrefs(const std::string& mode, const std::string& sdPath, const std::string& romfsPath,
                       PlatformPrefs& outPrefs, std::string& outError) {
    // Mode: auto (prefer SD), sd (force SD), romfs (force romfs)
    const std::string m = toLower(mode);
    const bool trySdFirst = (m == "auto" || m == "sd");
    const bool allowRomfs = (m != "sd");
    std::string body;
    if (trySdFirst) {
        if (readFile(sdPath, body)) {
            if (parsePlatformPrefsJson(body, outPrefs, outError)) {
                return true;
            }
            return false;
        } else if (m == "sd") {
            outError = "Platform prefs SD path missing: " + sdPath;
            return false;
        }
    }
    if (allowRomfs) {
        if (readFile(romfsPath, body)) {
            if (parsePlatformPrefsJson(body, outPrefs, outError)) {
                return true;
            }
            return false;
        }
    }
    // Fallback to built-in defaults
    outPrefs = defaultPlatformPrefs();
    if (outError.empty()) {
        outError = "Platform prefs not found; using built-in defaults.";
    }
    return true;
}

} // namespace romm
