#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace eris::data {

struct PackManifest {
    bool loaded = false;
    std::string pack_name;
    std::string language;
    std::string version;
    std::string author;
    std::string upstream_repo;
    std::string upstream_commit;
    std::string min_runtime_version;
    std::string generated_at;
    bool compatible = true;
    bool scopedTextures = false;
    std::string scopedSha;
};

// Parses eris-pack.json text. Returns false on invalid JSON or non-object root.
bool ParsePackManifest(std::string_view jsonText,
                       PackManifest& outManifest,
                       std::string_view runtimeVersion = ERIS_RUNTIME_VERSION,
                       std::string* outError = nullptr);

// Compares dotted semver strings (major.minor.patch). Returns true if current >= minimum.
bool IsRuntimeVersionCompatible(std::string_view currentVersion, std::string_view minVersion);

// Searches <modDir>/translations/eris-pack.json then <modDir>/eris-pack.json.
PackManifest LoadPackManifestFromDir(const std::string& modDir);

}  // namespace eris::data
