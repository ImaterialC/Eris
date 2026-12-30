#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <unordered_set>

namespace eris::data {
using Sig8 = std::array<uint8_t, 256>;
struct ImageAsset {
    std::string path, sha, scope;
    int size = 0, width = 0, height = 0;
    Sig8 signature{};
    std::string eventScope;
    std::vector<std::string> scopes;
    bool seasonal = false, alphaSlot = false;
};
using Variants = std::vector<ImageAsset>;
struct TextureIndex {
    std::string prefix, repo, commit;
    std::unordered_map<std::string, ImageAsset> atlases, textures, alpha;
    std::unordered_map<std::string, Variants> duplicates;
    std::vector<std::string> prefixes;
    std::string revision;
    std::unordered_set<std::string> blocked;
    std::unordered_map<std::string,std::unordered_map<std::string,Variants>> bindings;
    void ApplyOverrides(const std::vector<std::string>& add, const std::vector<std::string>& remove);
    bool Parse(std::string_view json);
    const ImageAsset* Alpha(const std::string& name, bool secondary) const;
};
struct Decision {
    const ImageAsset* image = nullptr;
    double distance = -1, margin = 0, second = -1;
    const char* reason = "dim_mismatch";
};
std::string BundleScope(std::string name);
const ImageAsset* Scoped(const Variants& variants, const std::string& scope);
inline constexpr double MaxTextureDistance = 0.085;
Decision Match(const Variants& variants, int width, int height, const Sig8& live,
               double max_distance = MaxTextureDistance, double min_margin = 0.045);
Decision MatchDuplicate(const Variants& variants, std::string_view name, const std::string& scope,
                        int width, int height, const Sig8& live);
}  // namespace eris::data
