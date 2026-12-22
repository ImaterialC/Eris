#pragma once
#include <string>
#include <vector>
#include <cstddef>

namespace BundleManager {
    bool Init();
    void Reload();

    // Checks if an asset logical name or file path has a local override file.
    // Returns true and populates outPath with the absolute path to the replacement file.
    bool HasOverride(const std::string& assetNameOrPath, std::string& outPath);

    // Checks if a path points directly inside the mod's translations directory.
    bool IsCustomPath(const std::string& path);

    size_t GetBundleCount();
    size_t GetMovieCount();
    size_t GetAudioCount();
}
