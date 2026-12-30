#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace eris::data {
using Sig8 = std::array<uint8_t, 256>;
struct ImageAsset {
    std::string path, sha, scope;
    int size = 0, width = 0, height = 0;
    Sig8 signature{};
};
using Variants = std::vector<ImageAsset>;
struct TextureIndex {
    std::string prefix, repo, commit;
    std::unordered_map<std::string, ImageAsset> atlases, textures, alpha;
    std::unordered_map<std::string, Variants> duplicates;
    std::vector<std::string> prefixes;
    bool Parse(std::string_view json);
    const ImageAsset* Alpha(const std::string& name, bool secondary) const;
};
struct Decision {
    const ImageAsset* image = nullptr;
    double distance = 1, margin = 0;
};
std::string BundleScope(std::string name);
const ImageAsset* Scoped(const Variants& variants, const std::string& scope);
Decision Match(const Variants& variants, int width, int height, const Sig8& live,
               double max_distance = 0.075, double min_margin = 0.025);
}  // namespace eris::data
