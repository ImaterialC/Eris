#include "data/pack_manifest.h"

#include "core/logger.h"

#include <array>
#include <cctype>
#include <fstream>
#include <sstream>

#include "yyjson.h"

namespace eris::data {

namespace {

std::array<int, 3> ParseSemver(std::string_view v) {
    std::array<int, 3> parts{0, 0, 0};
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) {
        v.remove_prefix(1);
    }
    size_t idx = 0;
    size_t pos = 0;
    while (pos < v.size() && idx < 3) {
        if (!std::isdigit(static_cast<unsigned char>(v[pos]))) {
            break;
        }
        int val = 0;
        while (pos < v.size() && std::isdigit(static_cast<unsigned char>(v[pos]))) {
            val = val * 10 + (v[pos] - '0');
            ++pos;
        }
        parts[idx++] = val;
        if (pos < v.size() && v[pos] == '.') {
            ++pos;
        } else {
            break;
        }
    }
    return parts;
}

std::string GetString(yyjson_val* obj, const char* key) {
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v && yyjson_is_str(v)) {
        const char* s = yyjson_get_str(v);
        if (s) return std::string(s, yyjson_get_len(v));
    }
    return "";
}

}  // namespace

bool IsRuntimeVersionCompatible(std::string_view currentVersion, std::string_view minVersion) {
    if (minVersion.empty()) return true;
    const auto cur = ParseSemver(currentVersion);
    const auto req = ParseSemver(minVersion);
    for (size_t i = 0; i < 3; ++i) {
        if (cur[i] != req[i]) {
            return cur[i] > req[i];
        }
    }
    return true;
}

bool ParsePackManifest(std::string_view jsonText,
                       PackManifest& outManifest,
                       std::string_view runtimeVersion,
                       std::string* outError) {
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(jsonText.data()),
        jsonText.size(),
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
        nullptr,
        &err);
    if (!doc) {
        if (outError) {
            *outError = err.msg ? err.msg : "Invalid JSON";
        }
        return false;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (outError) {
            *outError = "Root JSON value must be an object";
        }
        return false;
    }

    PackManifest m;
    m.loaded = true;
    m.pack_name = GetString(root, "name");
    if (m.pack_name.empty()) m.pack_name = GetString(root, "display_name");
    m.language = GetString(root, "language");
    m.version = GetString(root, "version");
    if (m.version.empty()) m.version = GetString(root, "patch_version");
    m.author = GetString(root, "author");
    if (m.author.empty()) m.author = GetString(root, "team");
    m.upstream_repo = GetString(root, "upstream_repo");
    m.upstream_commit = GetString(root, "upstream_commit");
    if (m.upstream_commit.empty()) m.upstream_commit = GetString(root, "retl_commit");
    m.min_runtime_version = GetString(root, "min_runtime_version");
    if (m.min_runtime_version.empty()) m.min_runtime_version = GetString(root, "min_liberis_version");
    auto caps = yyjson_obj_get(root,"capabilities");
    m.scopedTextures = yyjson_is_true(yyjson_obj_get(caps,"scoped_textures"));
    if (m.scopedTextures) m.scopedSha = GetString(caps,"scoped_texture_sha256");
    m.generated_at = GetString(root, "generated_at");
    m.compatible = IsRuntimeVersionCompatible(runtimeVersion, m.min_runtime_version);

    yyjson_doc_free(doc);
    outManifest = std::move(m);
    return true;
}

PackManifest LoadPackManifestFromDir(const std::string& modDir) {
    PackManifest manifest;
    const std::string candidates[2] = {
        modDir + "/translations/eris-pack.json",
        modDir + "/eris-pack.json",
    };

    for (const auto& path : candidates) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) continue;

        std::ostringstream ss;
        ss << file.rdbuf();
        std::string err;
        if (ParsePackManifest(ss.str(), manifest, ERIS_RUNTIME_VERSION, &err)) {
            log::Info("[Pack] Loaded '%s' (lang=%s, version=%s, author=%s, commit=%s, min_runtime=%s)",
                      manifest.pack_name.empty() ? "(unnamed)" : manifest.pack_name.c_str(),
                      manifest.language.empty() ? "unknown" : manifest.language.c_str(),
                      manifest.version.empty() ? "0" : manifest.version.c_str(),
                      manifest.author.empty() ? "unknown" : manifest.author.c_str(),
                      manifest.upstream_commit.empty() ? "none" : manifest.upstream_commit.c_str(),
                      manifest.min_runtime_version.empty() ? "none" : manifest.min_runtime_version.c_str());
            if (!manifest.compatible) {
                log::Warn("[Pack] Pack requires runtime >= %s (current: %s).",
                          manifest.min_runtime_version.c_str(), ERIS_RUNTIME_VERSION);
            }
            return manifest;
        }
        log::Warn("[Pack] Failed to parse '%s': %s", path.c_str(), err.c_str());
    }

    log::Info("[Pack] No eris-pack.json found (optional metadata).");
    return manifest;
}

}  // namespace eris::data
