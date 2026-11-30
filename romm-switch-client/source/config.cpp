#include "romm/config.hpp"
#include "romm/util.hpp"
#include "romm/paths.hpp"
#include "romm/logger.hpp"
#include "romm/json.hpp"
#include <initializer_list>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>
#include <cctype>
#include <sstream>

namespace romm {

// Timeouts must be at least 1 s: 0 would disable curl's stall detection, so a dead
// connection could hang a download (and app exit) indefinitely.
static bool setHttpTimeoutSeconds(long secs, Config& cfg) {
    if (secs < 1 || secs > 3600) {
        return false;
    }
    cfg.httpTimeoutSeconds = static_cast<int>(secs);
    return true;
}

namespace {
void setConfigError(std::string& outError, ErrorInfo* outInfo, const std::string& detail, ErrorCode code,
                    const char* userMessage) {
    outError = detail;
    if (!outInfo) {
        return;
    }
    outInfo->category = ErrorCategory::Config;
    outInfo->code = code;
    outInfo->httpStatus = 0;
    outInfo->retryable = false;
    outInfo->userMessage = userMessage;
    outInfo->detail = detail;
}
} // namespace

static bool hasSupportedHttpScheme(const std::string& url) {
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

// Strip trailing inline comments for dotenv-style parsing.
// Rules (pragmatic):
// - Full-line comments are handled elsewhere (# or ; after trimming).
// - For unquoted values: treat " #..." or " ;..." (comment delimiter preceded by whitespace) as a comment.
//   This preserves values like "abc#123" (no whitespace).
// - For quoted values: capture the quoted string and ignore any trailing " #..." / " ;...".
static void stripInlineComment(std::string& val) {
    val = util::trimmed(val);
    if (val.empty()) {
        return;
    }

    if (val.front() == '"') {
        // Parse a simple quoted value with basic backslash escaping.
        std::string out;
        out.reserve(val.size());
        bool escaped = false;
        size_t i = 1;
        for (; i < val.size(); ++i) {
            char c = val[i];
            if (escaped) {
                out.push_back(c);
                escaped = false;
                continue;
            }
            if (c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"') {
                // End quote.
                ++i;
                break;
            }
            out.push_back(c);
        }
        val = out;
        (void)i;
        return;
    }

    // Unquoted: strip a comment marker if preceded by whitespace.
    for (size_t i = 0; i < val.size(); ++i) {
        char c = val[i];
        if ((c == '#' || c == ';') && i > 0 && std::isspace(static_cast<unsigned char>(val[i - 1]))) {
            size_t cut = i;
            while (cut > 0 && std::isspace(static_cast<unsigned char>(val[cut - 1]))) {
                cut--;
            }
            val = val.substr(0, cut);
            val = util::trimmed(val);
            return;
        }
    }
}

// The KEY=VALUE lines of a .env file, keys lower-cased, with comments, quotes and "export" handled.
static std::vector<std::pair<std::string, std::string>> readEnvPairs(std::istream& in) {
    std::vector<std::pair<std::string, std::string>> pairs;
    std::string line;
    while (std::getline(in, line)) {
        line = util::trimmed(line);
        // Allow common "export KEY=VALUE" style lines.
        if (line.rfind("export ", 0) == 0) {
            line = line.substr(7);
            line = util::trimmed(line);
        }
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        auto pos = line.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        std::string key = util::toLowerAscii(line.substr(0, pos));
        std::string val = line.substr(pos + 1);
        key = util::trimmed(key);
        stripInlineComment(val);
        pairs.emplace_back(std::move(key), std::move(val));
    }
    return pairs;
}

static bool envTrue(const std::string& value) {
    const std::string v = util::toLowerAscii(value);
    return v == "1" || v == "true" || v == "yes";
}

static bool envSeconds(const std::string& value, long& secs) {
    char* end = nullptr;
    errno = 0;
    secs = std::strtol(value.c_str(), &end, 10);
    return errno == 0 && end != value.c_str() && *end == '\0';
}

// The .env keys the app reads; each is the same name as a config.json key, in lower case.
const char* const kEnvKeys[] = {"server_url",
                                "api_token",
                                "username",
                                "password",
                                "platform",
                                "download_dir",
                                "http_timeout_seconds",
                                "fat32_safe",
                                "log_level",
                                "speed_test_url",
                                "platform_prefs_mode",
                                "platform_prefs_sd",
                                "platform_prefs_romfs"};

static bool isEnvKey(const std::string& key) {
    for (const char* known : kEnvKeys) {
        if (key == known) {
            return true;
        }
    }
    return false;
}

// Releases before 0.3.5 read .env; it is now only converted into config.json (see migrateEnvFile),
// and read directly only if that conversion fails.
static bool parseEnv(const std::string& path, Config& outCfg) {
    std::ifstream f(path);
    if (!f) {
        return false;
    }
    for (const auto& [key, val] : readEnvPairs(f)) {
        if (key == "server_url") {
            outCfg.serverUrl = val;
        } else if (key == "api_token") {
            outCfg.apiToken = val;
        } else if (key == "username") {
            outCfg.username = val;
        } else if (key == "password") {
            outCfg.password = val;
        } else if (key == "platform") {
            outCfg.platform = val;
        } else if (key == "download_dir") {
            outCfg.downloadDir = val;
        } else if (key == "http_timeout_seconds") {
            long secs = 0;
            if (!envSeconds(val, secs) || !setHttpTimeoutSeconds(secs, outCfg)) {
                logWarn("Ignoring invalid HTTP_TIMEOUT_SECONDS (expected 1-3600): " + val);
            }
        } else if (key == "fat32_safe") {
            outCfg.fat32Safe = envTrue(val);
        } else if (key == "log_level") {
            outCfg.logLevel = util::toLowerAscii(val);
        } else if (key == "speed_test_url") {
            outCfg.speedTestUrl = val;
        } else if (key == "platform_prefs_mode") {
            outCfg.platformPrefsMode = val;
        } else if (key == "platform_prefs_sd") {
            outCfg.platformPrefsPathSd = val;
        } else if (key == "platform_prefs_romfs") {
            outCfg.platformPrefsPathRomfs = val;
        }
    }
    return true;
}

constexpr int kConfigSchemaLegacy = 0;
constexpr int kConfigSchemaCurrent = 1;

// Older key names a schema 0 file may use for each current key, tried in this order.
struct LegacyKeys {
    const char* key;
    std::initializer_list<const char*> aliases;
};

const LegacyKeys kLegacyKeys[] = {
    {"server_url", {"SERVER_URL", "serverUrl"}},
    {"api_token", {"API_TOKEN", "apiToken"}},
    {"username", {"USERNAME"}},
    {"password", {"PASSWORD"}},
    {"platform", {"PLATFORM", "platform_id"}},
    {"download_dir", {"DOWNLOAD_DIR", "downloadDir", "download_path"}},
    {"http_timeout_seconds", {"HTTP_TIMEOUT_SECONDS", "httpTimeoutSeconds", "timeout_seconds"}},
    {"fat32_safe", {"FAT32_SAFE", "fat32Safe", "fat32_split"}},
    {"log_level", {"LOG_LEVEL", "logLevel"}},
    {"speed_test_url", {"SPEED_TEST_URL", "speedTestUrl"}},
    {"platform_prefs_mode", {"PLATFORM_PREFS_MODE", "platformPrefsMode"}},
    {"platform_prefs_sd", {"PLATFORM_PREFS_SD", "platformPrefsSd"}},
    {"platform_prefs_romfs", {"PLATFORM_PREFS_ROMFS", "platformPrefsRomfs"}},
};

// `key` from the config object. A schema 0 file may name it the old way instead.
static json::Value configValue(json::Value obj, const char* key, int fileSchema) {
    json::Value value = obj[key];
    if (value || fileSchema != kConfigSchemaLegacy) {
        return value;
    }
    for (const auto& entry : kLegacyKeys) {
        if (std::string(entry.key) != key) {
            continue;
        }
        for (const char* alias : entry.aliases) {
            if (json::Value old = obj[alias]) {
                return old;
            }
        }
    }
    return value;
}

// The current name for `key`: itself, or what a schema 0 file's older name now is.
static std::string canonicalKey(const std::string& key) {
    for (const auto& entry : kLegacyKeys) {
        for (const char* alias : entry.aliases) {
            if (key == alias) {
                return entry.key;
            }
        }
    }
    return key;
}

static bool readSchemaVersion(json::Value obj, int& outVersion, std::string& outError) {
    outVersion = kConfigSchemaLegacy; // missing schema_version implies legacy schema.
    const json::Value version = obj["schema_version"];
    if (!version) {
        return true;
    }
    if (!version.isNumber()) {
        outError = "Invalid config JSON: schema_version must be a number.";
        return false;
    }
    const int64_t n = version.integer().value_or(0);
    if (n < 0) {
        outError = "Invalid config JSON: schema_version must be non-negative.";
        return false;
    }
    if (n > kConfigSchemaCurrent) {
        outError = "Unsupported config schema_version " + std::to_string(n) + "; max supported is " +
                   std::to_string(kConfigSchemaCurrent) + ".";
        return false;
    }
    outVersion = static_cast<int>(n);
    return true;
}

static bool parseJsonObject(json::Value obj, Config& outCfg, std::string& outError) {
    int fileSchema = kConfigSchemaLegacy;
    if (!readSchemaVersion(obj, fileSchema, outError)) {
        return false;
    }
    // Schema 0 differs only in key names, which configValue accepts.
    outCfg.schemaVersion = kConfigSchemaCurrent;

    auto getStr = [&](const char* key, std::string& out) {
        if (auto value = configValue(obj, key, fileSchema).string()) {
            out = *value;
        }
    };
    getStr("server_url", outCfg.serverUrl);
    getStr("api_token", outCfg.apiToken);
    getStr("username", outCfg.username);
    getStr("password", outCfg.password);
    getStr("platform", outCfg.platform);
    getStr("download_dir", outCfg.downloadDir);
    if (auto timeout = configValue(obj, "http_timeout_seconds", fileSchema).integer()) {
        if (!setHttpTimeoutSeconds(static_cast<long>(*timeout), outCfg)) {
            logWarn("Ignoring invalid http_timeout_seconds (expected 1-3600)");
        }
    }
    if (auto fat32 = configValue(obj, "fat32_safe", fileSchema).boolean()) {
        outCfg.fat32Safe = *fat32;
    }
    {
        std::string lvl;
        getStr("log_level", lvl);
        if (!lvl.empty()) {
            outCfg.logLevel = util::toLowerAscii(lvl);
        }
    }
    getStr("speed_test_url", outCfg.speedTestUrl);
    getStr("platform_prefs_mode", outCfg.platformPrefsMode);
    getStr("platform_prefs_sd", outCfg.platformPrefsPathSd);
    getStr("platform_prefs_romfs", outCfg.platformPrefsPathRomfs);

    // Written by the Settings screen.
    if (auto swap = obj["swap_ab"].boolean()) {
        outCfg.swapAB = *swap;
    }
    if (auto mode = obj["download_mode"].string()) {
        if (mode->empty() || *mode == "single_best" || *mode == "bundle_best" || *mode == "all_files") {
            outCfg.downloadMode = *mode;
        } else {
            logWarn("Ignoring unknown download_mode \"" + *mode + "\"");
        }
    }
    if (auto minutes = obj["burn_in_minutes"].integer()) {
        if (*minutes >= 0 && *minutes <= 60) {
            outCfg.burnInMinutes = static_cast<int>(*minutes);
        } else {
            logWarn("Ignoring burn_in_minutes outside 0-60");
        }
    }
    if (auto speedTest = obj["speed_test_on_start"].boolean()) {
        outCfg.speedTestOnStart = *speedTest;
    }
    if (auto saveSync = obj["save_sync"].boolean()) {
        outCfg.saveSync = *saveSync;
    }
    if (auto rule = obj["save_sync_conflict"].string()) {
        if (*rule == "ask" || *rule == "newest" || *rule == "server" || *rule == "console") {
            outCfg.saveSyncConflict = *rule;
        } else {
            logWarn("Ignoring unknown save_sync_conflict \"" + *rule + "\"");
        }
    }
    getStr("retroarch_saves_dir", outCfg.retroarchSavesDir);
    if (auto kept = obj["save_versions_kept"].integer()) {
        if (*kept >= 1 && *kept <= 50) {
            outCfg.saveVersionsKept = static_cast<int>(*kept);
        }
    }
    return true;
}

static bool parseJson(const std::string& path, Config& outCfg, std::string& outError) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file) {
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    json::Document doc;
    if (!doc.parse(content) || !doc.root().isObject()) {
        outError = "Invalid config JSON.";
        return true; // file found but bad
    }
    if (!parseJsonObject(doc.root(), outCfg, outError)) {
        return true; // file found but invalid/incompatible
    }
    return true;
}

// Replace `path` with `text`, keeping the previous file as `path`.bak. Horizon's rename does not
// replace an existing file, so each step removes its target first.
static bool replaceFile(const std::string& path, const std::string& text) {
    namespace fs = std::filesystem;
    const std::string tmp = path + ".tmp";
    const std::string bak = path + ".bak";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        out.flush();
        if (!out.good()) {
            return false;
        }
    }
    std::error_code ec;
    const bool hadOld = fs::exists(path, ec);
    if (hadOld) {
        fs::remove(bak, ec);
        fs::rename(path, bak, ec);
        if (ec) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec && hadOld) {
        std::error_code restore;
        fs::rename(bak, path, restore); // put the old file back
    }
    return !ec;
}

// Fold a .env into config.json and set the .env aside as .env.migrated. config.json keeps
// precedence on keys both set, as when both were read. False (leaving both files untouched) when
// there is no .env or anything fails, in which case both files are still read the old way.
static bool migrateEnvFile(const std::string& envPath, const std::string& jsonPath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(envPath, ec)) {
        return false;
    }
    std::vector<std::pair<std::string, std::string>> envPairs;
    {
        // Closed before the rename below: Horizon cannot rename an open file.
        std::ifstream env(envPath);
        if (!env) {
            return false;
        }
        envPairs = readEnvPairs(env);
    }
    json::Builder b;
    json::Node root = b.object();
    root.set("schema_version", kConfigSchemaCurrent);
    for (const auto& [key, val] : envPairs) {
        if (!isEnvKey(key)) {
            continue;
        }
        long secs = 0;
        if (key == "http_timeout_seconds" && envSeconds(val, secs)) {
            root.set(key.c_str(), static_cast<int64_t>(secs));
        } else if (key == "fat32_safe") {
            root.set(key.c_str(), envTrue(val));
        } else {
            root.set(key.c_str(), val);
        }
    }
    if (fs::exists(jsonPath, ec)) {
        std::string text;
        {
            std::ifstream in(jsonPath, std::ios::binary);
            text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
        json::Document doc;
        int schema = kConfigSchemaLegacy;
        std::string schemaError;
        if (!doc.parse(text) || !doc.root().isObject() || !readSchemaVersion(doc.root(), schema, schemaError)) {
            logLine("Not converting .env: config.json needs fixing first.");
            return false;
        }
        for (auto [key, value] : doc.root().members()) {
            if (key == "schema_version") {
                continue;
            }
            // An older config.json's key names become the current ones, which it overrides.
            root.set((schema == kConfigSchemaLegacy ? canonicalKey(key) : key).c_str(), value);
        }
    }
    if (!replaceFile(jsonPath, b.write(root, true) + "\n")) {
        logError("Could not write config.json; still reading .env.");
        return false;
    }
    const std::string migrated = envPath + ".migrated";
    fs::remove(migrated, ec);
    fs::rename(envPath, migrated, ec);
    if (ec) {
        // config.json already holds everything, so reading the .env too changes nothing.
        logWarn("Converted .env into config.json but could not rename it: " + ec.message());
    } else {
        logLine("Converted .env into config.json; the old file is now .env.migrated.");
    }
    return true;
}

bool saveSettings(const Config& cfg, std::string& outError, const std::string& jsonPath) {
    outError.clear();
    json::Builder b;
    json::Node root = b.object();
    root.set("schema_version", kConfigSchemaCurrent);
    std::error_code ec;
    if (std::filesystem::exists(jsonPath, ec)) {
        std::string text;
        {
            std::ifstream in(jsonPath, std::ios::binary);
            text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
        json::Document doc;
        int schema = kConfigSchemaLegacy;
        if (!doc.parse(text, &outError) || !doc.root().isObject() || !readSchemaVersion(doc.root(), schema, outError)) {
            outError = "config.json could not be read, so settings were not saved: " + outError;
            return false;
        }
        // Everything else in the file is kept, under its current name.
        for (auto [key, value] : doc.root().members()) {
            if (key != "schema_version") {
                root.set((schema == kConfigSchemaLegacy ? canonicalKey(key) : key).c_str(), value);
            }
        }
    }
    root.set("swap_ab", cfg.swapAB)
        .set("fat32_safe", cfg.fat32Safe)
        .set("download_dir", cfg.downloadDir)
        .set("download_mode", cfg.downloadMode)
        .set("burn_in_minutes", cfg.burnInMinutes)
        .set("log_level", cfg.logLevel)
        .set("speed_test_on_start", cfg.speedTestOnStart)
        .set("save_sync", cfg.saveSync)
        .set("save_sync_conflict", cfg.saveSyncConflict);
    if (!replaceFile(jsonPath, b.write(root, true) + "\n")) {
        outError = "Could not write " + jsonPath;
        return false;
    }
    return true;
}

bool loadConfig(Config& outCfg, std::string& outError, ErrorInfo* outInfo, const std::string& envPath,
                const std::string& jsonPath) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    outError.clear();

    // One settings file: an old .env is converted the first time. Only if that fails is it still read.
    const bool envTried = !migrateEnvFile(envPath, jsonPath) && parseEnv(envPath, outCfg);
    const bool jsonTried = parseJson(jsonPath, outCfg, outError);

    if (!envTried && !jsonTried) {
        setConfigError(outError, outInfo, "Missing config: place config.json at " + jsonPath, ErrorCode::ConfigMissing,
                       "Configuration file is missing.");
        return false;
    }

    if (outCfg.serverUrl.empty() || outCfg.downloadDir.empty()) {
        if (outError.empty()) {
            setConfigError(outError, outInfo, "Config missing server_url or download_dir.",
                           ErrorCode::MissingRequiredField, "Required config field is missing.");
        } else if (outInfo) {
            *outInfo = classifyError(outError, ErrorCategory::Config);
        }
        return false;
    }

    if (!hasSupportedHttpScheme(outCfg.serverUrl)) {
        setConfigError(outError, outInfo, "server_url must start with http:// or https://.",
                       ErrorCode::ConfigUnsupported, "Server URL must use http or https.");
        return false;
    }

    outError.clear();
    return true;
}

} // namespace romm
