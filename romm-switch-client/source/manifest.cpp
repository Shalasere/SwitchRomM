#include "romm/manifest.hpp"
#include "romm/models.hpp"
#include "romm/json.hpp"
#include <algorithm>
#include <unordered_map>

namespace romm {

std::string manifestToJson(const Manifest& m) {
    json::Builder b;
    json::Node root = b.object();
    root.set("romm_id", m.rommId).set("file_id", m.fileId).set("fs_name", m.fsName);
    if (!m.title.empty()) {
        root.set("title", m.title);
    }
    root.set("url", m.url).set("total_size", m.totalSize).set("part_size", m.partSize);
    json::Node parts = b.array();
    for (const auto& p : m.parts) {
        json::Node part = b.object();
        part.set("index", p.index).set("size", p.size).set("sha256", p.sha256);
        if (p.completed) {
            part.set("done", true);
        }
        parts.push(part);
    }
    root.set("parts", parts);
    if (!m.validator.empty()) {
        root.set("validator", m.validator);
    }
    if (!m.failureReason.empty()) {
        root.set("failure_reason", m.failureReason);
    }
    return b.write(root);
}

bool manifestFromJson(const std::string& text, Manifest& out, std::string& err) {
    out = Manifest{};
    json::Document doc;
    const json::Value obj = doc.parse(text) ? doc.root() : json::Value();
    if (!obj.isObject()) {
        err = "Invalid manifest JSON";
        return false;
    }
    out.rommId = obj["romm_id"].stringOr();
    out.fileId = obj["file_id"].stringOr();
    out.fsName = obj["fs_name"].stringOr();
    out.title = obj["title"].stringOr();
    out.url = obj["url"].stringOr();
    out.totalSize = static_cast<uint64_t>(obj["total_size"].integer().value_or(0));
    out.partSize = static_cast<uint64_t>(obj["part_size"].integer().value_or(0));
    out.failureReason = obj["failure_reason"].stringOr();
    out.validator = obj["validator"].stringOr();
    for (json::Value v : obj["parts"].items()) {
        if (!v.isObject()) {
            continue;
        }
        ManifestPart p;
        p.index = static_cast<int>(v["index"].integer().value_or(p.index));
        p.size = static_cast<uint64_t>(v["size"].integer().value_or(0));
        p.sha256 = v["sha256"].stringOr();
        p.completed = v["done"].boolean().value_or(false);
        out.parts.push_back(p);
    }

    if (out.rommId.empty() || out.fileId.empty() || out.fsName.empty() || out.url.empty() || out.totalSize == 0 ||
        out.partSize == 0) {
        err = "Manifest missing required fields";
        return false;
    }
    return true;
}

ResumePlan planResume(const Manifest& m, const std::vector<std::pair<int, uint64_t>>& observedParts) {
    ResumePlan plan;

    // Build quick lookups for expected and observed sizes.
    std::unordered_map<int, uint64_t> expected;
    expected.reserve(m.parts.size());
    for (const auto& p : m.parts) {
        expected[p.index] = p.size;
    }
    std::unordered_map<int, uint64_t> observed;
    observed.reserve(observedParts.size());
    for (const auto& pr : observedParts) {
        observed[pr.first] = pr.second;
    }

    // Walk contiguous parts from index 0. Stop at the first missing/invalid/partial.
    int idx = 0;
    while (true) {
        auto expIt = expected.find(idx);
        if (expIt == expected.end()) {
            break; // manifest doesn't expect this index
        }

        auto obsIt = observed.find(idx);
        if (obsIt == observed.end()) {
            break; // missing part stops contiguity
        }

        uint64_t expectedSize = expIt->second;
        uint64_t haveSize = obsIt->second;

        if (haveSize == expectedSize) {
            plan.validParts.push_back(idx);
            plan.bytesHave += expectedSize;
            observed.erase(obsIt);
            ++idx;
            continue;
        }

        if (haveSize > 0 && haveSize < expectedSize) {
            // Allow exactly one partial part at the first missing index.
            plan.partialIndex = idx;
            plan.partialBytes = haveSize;
            plan.bytesHave += haveSize;
            observed.erase(obsIt);
        } else {
            // Wrong size or oversized: mark invalid and stop.
            plan.invalidParts.push_back(idx);
            observed.erase(obsIt);
        }
        break; // any deviation stops contiguity
    }

    // Anything observed beyond the contiguous boundary is invalid.
    for (const auto& kv : observed) {
        plan.invalidParts.push_back(kv.first);
    }

    plan.bytesNeed = (m.totalSize > plan.bytesHave) ? (m.totalSize - plan.bytesHave) : 0;
    return plan;
}

bool manifestCompatible(const Manifest& m, const Game& g, uint64_t expectedTotalSize, uint64_t expectedPartSize) {
    if (expectedTotalSize != 0 && m.totalSize != expectedTotalSize) {
        return false;
    }
    // A file that fits in one part has the same single part whatever the split size, so a change
    // of the FAT32 setting only matters for files that are actually split.
    const bool singlePartEitherWay = m.totalSize <= m.partSize && m.totalSize <= expectedPartSize;
    if (expectedPartSize != 0 && m.partSize != expectedPartSize && !singlePartEitherWay) {
        return false;
    }
    if (!g.id.empty() && !m.rommId.empty() && m.rommId != g.id) {
        return false;
    }
    if (!g.fileId.empty() && !m.fileId.empty() && m.fileId != g.fileId) {
        return false;
    }
    // If we have strong identifiers (rommId/fileId), tolerate URL changes (tokens/hosts).
    bool haveStrongId = !g.id.empty() && !m.rommId.empty();
    haveStrongId = haveStrongId || (!g.fileId.empty() && !m.fileId.empty());
    if (!haveStrongId) {
        if (!g.downloadUrl.empty() && !m.url.empty() && m.url != g.downloadUrl) {
            return false;
        }
    }
    return true;
}

} // namespace romm
