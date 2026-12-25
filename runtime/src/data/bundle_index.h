#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace eris::data {

// Indexes replacement files under translations/{bundles,movies,audio}/ recursively.
// Covers PriconneRe-TL data AssetBundles (storydata_*.unity3d, storydata_movie_*.unity3d,
// lipsync_love_*.unity3d, lipsyncothers_gacha_*.unity3d), CRIWARE .usm movies, and .acb/.awb audio.
// NOTE: Does NOT filter or reject by UnityFS major version — data-only bundles remain swappable.
class BundleIndex {
public:
    void Clear();
    void ScanTranslationsDir(const std::string& translationsDir);

    bool HasOverride(std::string_view assetNameOrPath, std::string& outPath) const;
    bool IsCustomPath(std::string_view path) const;

    size_t GetBundleCount() const { return bundleCount_; }
    size_t GetMovieCount() const { return movieCount_; }
    size_t GetAudioCount() const { return audioCount_; }
    size_t GetKeyCount() const { return map_.size(); }

private:
    void RegisterFile(const std::string& fullPath, const std::string& categoryRelPath);
    void ScanCategory(const std::string& rootDir, const std::string& category, size_t& count);

    std::string translationsDirNorm_;
    std::unordered_map<std::string, std::string> map_;
    size_t bundleCount_ = 0;
    size_t movieCount_ = 0;
    size_t audioCount_ = 0;
};

}  // namespace eris::data
