#include "romm/save_api.hpp"

#include "romm/auth.hpp"
#include "romm/http_common.hpp"
#include "romm/json.hpp"
#include "romm/logger.hpp"
#include "romm/save_files.hpp"
#include "romm/util.hpp"

#include <chrono>
#include <random>

namespace romm {

namespace {

constexpr size_t kMaxSaveBytes = 64 * 1024 * 1024; // RetroArch battery saves are kilobytes to a few MB
constexpr const char* kSlot = "autosave";
constexpr const char* kEmulator = "retroarch";

SaveApiResult resultFor(bool transportOk, const HttpTransaction& tx, const std::string& transportError,
                        const char* what) {
    SaveApiResult result;
    if (!transportOk) {
        result.error = std::string(what) + ": " + transportError;
        return result;
    }
    const int code = tx.parsed.statusCode;
    if (code >= 200 && code < 300) {
        result.status = SaveApiStatus::Ok;
    } else if (code == 401 || code == 403) {
        result.status = SaveApiStatus::NotPermitted;
        result.error = "RomM refused access to saves.";
    } else if (code == 409) {
        result.status = SaveApiStatus::Conflict;
        result.error = "RomM has a newer save than this console last synced.";
    } else {
        result.error = std::string(what) + ": HTTP " + std::to_string(code);
    }
    return result;
}

std::vector<std::pair<std::string, std::string>> headersFor(const Config& cfg, const std::string& url) {
    std::vector<std::pair<std::string, std::string>> headers{{"Accept", "application/json"}};
    const std::string auth = authorizationForUrl(cfg, url);
    if (!auth.empty()) {
        headers.emplace_back("Authorization", auth);
    }
    return headers;
}

ServerSave saveFromJson(json::Value v) {
    ServerSave save;
    save.id = v["id"].text();
    save.fileName = v["file_name"].stringOr();
    save.md5 = util::toLowerAscii(v["content_hash"].stringOr());
    save.sizeBytes = v["file_size_bytes"].unsignedOr0();
    save.updatedAt = v["updated_at"].stringOr();
    return save;
}

std::string boundary() {
    std::mt19937_64 rng(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    return "----SwitchRomM" + std::to_string(rng());
}

// File names in a multipart header: keep them printable and without quotes.
std::string safeFieldFileName(const std::string& name) {
    std::string out;
    for (char c : name) {
        out.push_back(c == '"' || c == '\r' || c == '\n' || c == '\\' ? '_' : c);
    }
    return out;
}

} // namespace

bool newestSaveFromJson(const std::string& body, std::optional<ServerSave>& out, std::string& err) {
    out.reset();
    json::Document doc;
    if (!doc.parse(body, &err)) {
        err = "RomM's save list could not be read: " + err;
        return false;
    }
    const json::Value list = doc.root().isArray() ? doc.root() : doc.root()["items"];
    std::optional<int64_t> newestTime;
    for (json::Value v : list.items()) {
        if (!v.isObject() || v["missing_from_fs"].boolean().value_or(false) || v["emulator"].stringOr() != kEmulator) {
            continue;
        }
        ServerSave save = saveFromJson(v);
        if (save.id.empty()) {
            continue;
        }
        const auto time = parseIsoTime(save.updatedAt);
        if (!out || (time && (!newestTime || *time > *newestTime))) {
            newestTime = time;
            out = std::move(save);
        }
    }
    return true;
}

SaveApiResult fetchNewestSave(const Config& cfg, const std::string& romId, std::optional<ServerSave>& out) {
    out.reset();
    const std::string url = cfg.serverUrl + "/api/saves?rom_id=" + util::urlEncode(romId);
    HttpRequestOptions opts;
    opts.timeoutSec = cfg.httpTimeoutSeconds;
    opts.maxBodyBytes = 4 * 1024 * 1024;
    HttpTransaction tx;
    std::string err;
    const bool ok = httpRequestBuffered("GET", url, headersFor(cfg, url), opts, tx, err);
    SaveApiResult result = resultFor(ok, tx, err, "Listing saves failed");
    if (result.status == SaveApiStatus::Ok && !newestSaveFromJson(tx.body, out, result.error)) {
        result.status = SaveApiStatus::Failed;
    }
    return result;
}

SaveApiResult uploadSave(const Config& cfg, const std::string& romId, const std::string& fileName,
                         const std::string& bytes, int keepVersions, bool overwrite, ServerSave& out) {
    std::string url = cfg.serverUrl + "/api/saves?rom_id=" + util::urlEncode(romId) + "&slot=" + kSlot +
                      "&emulator=" + kEmulator + "&autocleanup=true&autocleanup_limit=" + std::to_string(keepVersions);
    if (!cfg.deviceId.empty()) {
        url += "&device_id=" + util::urlEncode(cfg.deviceId);
    }
    if (overwrite) {
        url += "&overwrite=true";
    }
    const std::string mark = boundary();
    HttpRequestOptions opts;
    opts.timeoutSec = cfg.httpTimeoutSeconds;
    opts.maxBodyBytes = 1024 * 1024;
    opts.requestBody = "--" + mark + "\r\nContent-Disposition: form-data; name=\"saveFile\"; filename=\"" +
                       safeFieldFileName(fileName) + "\"\r\nContent-Type: application/octet-stream\r\n\r\n" + bytes +
                       "\r\n--" + mark + "--\r\n";
    auto headers = headersFor(cfg, url);
    headers.emplace_back("Content-Type", "multipart/form-data; boundary=" + mark);
    HttpTransaction tx;
    std::string err;
    const bool ok = httpRequestBuffered("POST", url, headers, opts, tx, err);
    SaveApiResult result = resultFor(ok, tx, err, "Uploading the save failed");
    if (result.status == SaveApiStatus::Ok) {
        json::Document doc;
        if (doc.parse(tx.body) && doc.root().isObject()) {
            out = saveFromJson(doc.root());
        }
        if (out.md5.empty()) {
            out.md5 = md5Hex(bytes);
        }
    }
    return result;
}

SaveApiResult fetchRomName(const Config& cfg, const std::string& romId, std::string& outName) {
    const std::string url = cfg.serverUrl + "/api/roms/" + util::urlEncode(romId);
    HttpRequestOptions opts;
    opts.timeoutSec = cfg.httpTimeoutSeconds;
    opts.maxBodyBytes = 4 * 1024 * 1024;
    HttpTransaction tx;
    std::string err;
    const bool ok = httpRequestBuffered("GET", url, headersFor(cfg, url), opts, tx, err);
    SaveApiResult result = resultFor(ok, tx, err, "Looking up the game failed");
    if (result.status == SaveApiStatus::Ok) {
        json::Document doc;
        if (!doc.parse(tx.body) || !doc.root().isObject()) {
            result.status = SaveApiStatus::Failed;
            result.error = "RomM's answer about the game could not be read";
        } else {
            outName = doc.root()["name"].stringOr();
        }
    }
    return result;
}

SaveApiResult downloadSave(const Config& cfg, const ServerSave& save, std::string& outBytes) {
    std::string url = cfg.serverUrl + "/api/saves/" + util::urlEncode(save.id) + "/content";
    if (!cfg.deviceId.empty()) {
        url += "?device_id=" + util::urlEncode(cfg.deviceId);
    }
    HttpRequestOptions opts;
    opts.timeoutSec = cfg.httpTimeoutSeconds;
    opts.maxBodyBytes = kMaxSaveBytes;
    HttpTransaction tx;
    std::string err;
    const bool ok = httpRequestBuffered("GET", url, headersFor(cfg, url), opts, tx, err);
    SaveApiResult result = resultFor(ok, tx, err, "Downloading the save failed");
    if (result.status == SaveApiStatus::Ok) {
        outBytes = std::move(tx.body);
    }
    return result;
}

} // namespace romm
