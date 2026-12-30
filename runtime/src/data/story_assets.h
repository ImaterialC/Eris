#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace eris::data {

struct StoryAsset {
    int32_t id = 0;
    std::string path;
    std::string checksum;
    std::string script;
    std::string manifest;
    bool Verify() const;
};

using StoryAssets = std::unordered_map<std::string, StoryAsset>;
StoryAssets IndexStoryAssets(const std::string& root);
int32_t StoryAssetId(std::string_view filename);
std::string Sha256(std::string_view bytes);
bool VerifyCoreEntry(const std::string& directory, const std::string& filename, const std::string& digest);

}  // namespace eris::data
