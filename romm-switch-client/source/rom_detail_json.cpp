#include "romm/api_json.hpp"

#include "romm/logger.hpp"
#include "romm/server_url.hpp"
#include "romm/util.hpp"

#include <cstdlib>

// /api/roms/{id}: a ROM's files, where each goes in the download folder, and which one is "the ROM".
namespace romm {

namespace {

std::string fileNameOf(json::Value fo) {
    for (const char* key : {"file_name", "name", "full_path"}) {
        if (auto value = fo[key].string()) {
            return util::stripLeadingSlashes(*value);
        }
    }
    return std::string();
}

// File ids are numbers in RomM; older servers sent strings.
std::string fileIdOf(json::Value fo) {
    const json::Value id = fo["id"];
    return id.isNumber() ? std::to_string(id.unsignedOr0()) : id.stringOr();
}

uint64_t fileSizeOf(json::Value fo) {
    for (const char* key : {"file_size_bytes", "size_bytes"}) {
        if (fo[key].isNumber()) {
            return fo[key].unsignedOr0();
        }
    }
    const json::Value size = fo["size"];
    if (auto text = size.string()) {
        return std::strtoull(text->c_str(), nullptr, 10);
    }
    return size.unsignedOr0();
}

// RomM 5.4 gives each file's library path (full_path, or file_path + file_name) and the ROM's
// own full_path. When the ROM is a folder, a file's path inside it is that prefix stripped;
// a single-file ROM's full_path is the file itself, so the file name is used as-is.
class RomFolder {
public:
    explicit RomFolder(json::Value rom) {
        if (auto path = rom["full_path"].string()) {
            dir_ = util::stripLeadingSlashes(*path);
            while (!dir_.empty() && dir_.back() == '/') {
                dir_.pop_back();
            }
        }
    }

    std::string pathInRom(const std::string& libraryPath, const std::string& name) const {
        const std::string full = util::stripLeadingSlashes(libraryPath);
        if (!dir_.empty() && full.size() > dir_.size() + 1 && full.compare(0, dir_.size(), dir_) == 0 &&
            full[dir_.size()] == '/') {
            return util::stripLeadingSlashes(full.substr(dir_.size() + 1));
        }
        return name;
    }

private:
    std::string dir_;
};

// Where the file goes inside the ROM's download folder.
std::string relativePathOf(json::Value fo, const std::string& name, const RomFolder& folder) {
    if (auto path = fo["path"].string()) {
        return util::stripLeadingSlashes(*path); // fixture servers and older RomM releases
    }
    if (auto full = fo["full_path"].string()) {
        return folder.pathInRom(*full, name);
    }
    if (auto dir = fo["file_path"].string(); dir && !name.empty()) {
        return folder.pathInRom(*dir + "/" + name, name);
    }
    return std::string();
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
    const std::string lower = util::toLowerAscii(fileName);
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

bool parseDetailedRom(const Config& cfg, const std::string& body, Game& g, std::string& outError, ErrorInfo* outInfo) {
    json::Document doc;
    if (!doc.parse(body) || !doc.root().isObject()) {
        setApiError(outError, outInfo, "Failed to parse DetailedRom JSON", ErrorCategory::Parse);
        return false;
    }
    const json::Value obj = doc.root();
    readCoverUrl(obj, cfg.serverUrl, g.coverUrl);

    if (!obj["files"].isArray()) {
        setApiError(outError, outInfo, "DetailedRom has no files array", ErrorCategory::Data);
        return false;
    }

    const RomFolder folder(obj);
    g.files.clear();
    PrimaryFile primary;
    size_t missingGameFiles = 0;
    std::string firstMissingName;
    for (json::Value fo : obj["files"].items()) {
        if (!fo.isObject()) {
            continue;
        }
        RomFile file;
        file.name = fileNameOf(fo);
        file.id = fileIdOf(fo);
        file.sizeBytes = fileSizeOf(fo);
        file.path = relativePathOf(fo, file.name, folder);
        file.category = fo["category"].stringOr();

        // RomM keeps a file's record after it disappears from its library and flags it; requesting it
        // would only earn a 404, so leave it out and report it if it is part of the game itself.
        if (fo["missing_from_fs"].boolean().value_or(false)) {
            logInfo("Skipping file missing on the server: " + (file.path.empty() ? file.name : file.path), "API");
            const std::string category = util::toLowerAscii(file.category);
            if ((category.empty() || category == "game") && missingGameFiles++ == 0) {
                firstMissingName = file.name.empty() ? file.path : file.name;
            }
            continue;
        }

        file.url = absoluteServerUrl(fo["download_url"].stringOr(), cfg.serverUrl);
        if (file.url.empty() && !file.id.empty() && !file.name.empty()) {
            file.url = absoluteServerUrl("/api/roms/" + util::urlEncode(file.id) + "/files/content/" +
                                             util::urlEncode(file.name),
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
bool parseDetailedRomTest(const Config& cfg, const std::string& body, Game& g, std::string& err) {
    return parseDetailedRom(cfg, body, g, err, nullptr);
}
#endif

} // namespace romm
