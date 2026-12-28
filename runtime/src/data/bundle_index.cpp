#include "data/bundle_index.h"

#include "core/logger.h"
#include "core/text_utils.h"

#include <filesystem>
#include "data/story_assets.h"

namespace eris::data {

void BundleIndex::Clear() {
    translationsDirNorm_.clear();
    map_.clear();
    bundleCount_ = 0;
    movieCount_ = 0;
    audioCount_ = 0;
}

void BundleIndex::RegisterFile(const std::string& fullPath, const std::string& categoryRelPath) {
    const std::string normRel = text::NormalizeSlashes(categoryRelPath);
    const std::string lowerRel = text::ToLowerAscii(normRel);

    // 1. Category-qualified relative path (e.g. "bundles/storydata_movie_200000103.unity3d").
    map_[lowerRel] = fullPath;

    // 2. Basename and Cygames logical prefixes (a/, b/, m/, s/).
    const size_t lastSlash = normRel.find_last_of('/');
    const std::string filename = (lastSlash != std::string::npos) ? normRel.substr(lastSlash + 1) : normRel;
    const std::string lowerFilename = text::ToLowerAscii(filename);
    map_[lowerFilename] = fullPath;
    map_["a/" + lowerFilename] = fullPath;
    map_["b/" + lowerFilename] = fullPath;
    map_["m/" + lowerFilename] = fullPath;
    map_["s/" + lowerFilename] = fullPath;

    // 3. Relative path inside category (e.g. "t/story_100101001.usm").
    const size_t firstSlash = normRel.find_first_of('/');
    if (firstSlash != std::string::npos) {
        const std::string lowerSub = text::ToLowerAscii(normRel.substr(firstSlash + 1));
        map_[lowerSub] = fullPath;
        map_["a/" + lowerSub] = fullPath;
        map_["b/" + lowerSub] = fullPath;
        map_["m/" + lowerSub] = fullPath;
        map_["s/" + lowerSub] = fullPath;
    }

    // 4. Extensionless key (e.g. "storydata_100101001", "cutin_100101").
    const size_t dot = lowerFilename.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        const std::string noExt = lowerFilename.substr(0, dot);
        map_[noExt] = fullPath;
        map_["a/" + noExt] = fullPath;
        map_["b/" + noExt] = fullPath;
        map_["m/" + noExt] = fullPath;
        map_["s/" + noExt] = fullPath;
    }
}

void BundleIndex::ScanCategory(const std::string& rootDir, const std::string& category, size_t& count) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(rootDir, ec) || ec) {
        return;
    }

    for (fs::recursive_directory_iterator it(rootDir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) continue;

        const fs::path fullPath = it->path();
        if (it->is_symlink(entryEc) || entryEc ||
            StoryAssetId(text::ToLowerAscii(fullPath.filename().string())) ||
            StoryAssetId(text::ToLowerAscii(fullPath.stem().string()))) continue;
        const fs::path relPath = fs::relative(fullPath, rootDir, entryEc);
        if (entryEc) continue;

        RegisterFile(fullPath.string(), category + "/" + relPath.generic_string());
        ++count;
    }
}

void BundleIndex::ScanTranslationsDir(const std::string& translationsDir) {
    Clear();
    translationsDirNorm_ = text::NormalizeSlashes(translationsDir);
    while (!translationsDirNorm_.empty() && translationsDirNorm_.back() == '/') {
        translationsDirNorm_.pop_back();
    }

    ScanCategory(translationsDir + "/bundles", "bundles", bundleCount_);
    ScanCategory(translationsDir + "/movies", "movies", movieCount_);
    ScanCategory(translationsDir + "/audio", "audio", audioCount_);

    log::Info("[BundleIndex] Indexed %zu keys (bundles=%zu, movies=%zu, audio=%zu).",
              map_.size(), bundleCount_, movieCount_, audioCount_);
}

bool BundleIndex::HasOverride(std::string_view assetNameOrPath, std::string& outPath) const {
    if (assetNameOrPath.empty()) return false;
    const std::string lower = text::ToLowerAscii(text::NormalizeSlashes(assetNameOrPath));

    auto it = map_.find(lower);
    if (it != map_.end()) {
        outPath = it->second;
        return true;
    }

    const size_t slash = lower.find_last_of('/');
    if (slash != std::string::npos) {
        const std::string filename = lower.substr(slash + 1);
        it = map_.find(filename);
        if (it != map_.end()) {
            outPath = it->second;
            return true;
        }
    }

    return false;
}

bool BundleIndex::IsCustomPath(std::string_view path) const {
    if (path.empty() || translationsDirNorm_.empty()) return false;
    namespace fs = std::filesystem;
    auto normalized = [](const fs::path& input) {
        auto p = text::ToLowerAscii(input.lexically_normal().generic_string());
        for (auto alias : {"/sdcard/", "/storage/self/primary/", "/mnt/sdcard/"}) {
            if (p.find(alias) == 0) p.replace(0, std::string(alias).size(), "/storage/emulated/0/");
        }
        return p;
    };
    auto within = [&](const fs::path& root, const fs::path& file) {
        auto dir = normalized(root), candidate = normalized(file);
        return candidate == dir || candidate.find(dir + "/") == 0;
    };
    fs::path file(text::NormalizeSlashes(path));
    if (within(translationsDirNorm_, file)) return true;
    std::error_code ec;
    auto root = fs::weakly_canonical(translationsDirNorm_, ec);
    if (ec) return false;
    auto real = fs::weakly_canonical(file, ec);
    return !ec && within(root, real);
}

}  // namespace eris::data
