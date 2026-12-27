#include "bundle_mgr.h"
#include "config.h"
#include "logger.h"
#include "platform.h"
#include <unordered_map>
#include <mutex>
#include <algorithm>
#include <cctype>

namespace BundleManager {
    static std::mutex g_mutex;
    static std::unordered_map<std::string, std::string> g_overrideMap; // lowerKey -> fullPath
    static std::string g_translationsDir;
    static size_t g_bundleCount = 0;
    static size_t g_movieCount = 0;
    static size_t g_audioCount = 0;

    static std::string ToLower(std::string s) {
        for (char& c : s) {
            c = (char)tolower((unsigned char)c);
        }
        return s;
    }

    static std::string NormalizeSlashes(std::string s) {
        for (char& c : s) {
            if (c == '\\') c = '/';
        }
        return s;
    }

    static bool IsMetadataOrNonAssetFile(const std::string& lowerFilename) {
        if (lowerFilename.empty() || lowerFilename[0] == '.') return true;
        if (lowerFilename == "thumbs.db") return true;
        size_t dot = lowerFilename.rfind('.');
        if (dot == std::string::npos) return false;
        std::string ext = lowerFilename.substr(dot);
        return ext == ".json" || ext == ".txt" || ext == ".md" ||
               ext == ".tmp"  || ext == ".bak" || ext == ".log" ||
               ext == ".meta";
    }

    static bool RegisterFile(const std::string& fullPath, const std::string& relPath) {
        std::string normRel = NormalizeSlashes(relPath);
        std::string lowerRel = ToLower(normRel);

        size_t slash = normRel.find_last_of('/');
        std::string filename = (slash != std::string::npos) ? normRel.substr(slash + 1) : normRel;
        std::string lowerFilename = ToLower(filename);
        if (IsMetadataOrNonAssetFile(lowerFilename)) {
            return false;
        }

        // 1. Full relative path: e.g. "bundles/storydata_movie_200000103.unity3d"
        g_overrideMap[lowerRel] = fullPath;

        // 2. Strip folder prefix: e.g. "storydata_movie_200000103.unity3d"
        g_overrideMap[lowerFilename] = fullPath;

        // 3. Official Cygames logical prefixes:
        // m/ for movies, a/ or b/ for bundles and sound
        g_overrideMap["m/" + lowerFilename] = fullPath;
        g_overrideMap["a/" + lowerFilename] = fullPath;
        g_overrideMap["b/" + lowerFilename] = fullPath;
        g_overrideMap["s/" + lowerFilename] = fullPath;

        // Also if relPath had subfolders (e.g. "movies/t/story_100101001.usm"):
        size_t firstSlash = normRel.find_first_of('/');
        if (firstSlash != std::string::npos) {
            std::string subPath = normRel.substr(firstSlash + 1); // "t/story_100101001.usm"
            std::string lowerSub = ToLower(subPath);
            g_overrideMap[lowerSub] = fullPath;
            g_overrideMap["m/" + lowerSub] = fullPath;
            g_overrideMap["a/" + lowerSub] = fullPath;
            g_overrideMap["b/" + lowerSub] = fullPath;
        }

        // 4. Strip extension: e.g. "cutin_100101"
        size_t dot = lowerFilename.rfind('.');
        if (dot != std::string::npos) {
            std::string noExt = lowerFilename.substr(0, dot);
            g_overrideMap[noExt] = fullPath;
            g_overrideMap["m/" + noExt] = fullPath;
            g_overrideMap["a/" + noExt] = fullPath;
            g_overrideMap["b/" + noExt] = fullPath;
        }
        return true;
    }

    static void ScanDirectoryRecursive(const std::string& rootDir, const std::string& subDir, const std::string& category, size_t& count) {
        std::string searchDir = rootDir;
        if (!subDir.empty()) {
            searchDir += "/" + subDir;
        }

        std::string searchPattern = searchDir + "/*";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(searchPattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;

            std::string relPath = subDir.empty() ? fd.cFileName : (subDir + "/" + fd.cFileName);
            std::string fullPath = rootDir + "/" + relPath;

            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ScanDirectoryRecursive(rootDir, relPath, category, count);
            } else {
                if (RegisterFile(fullPath, category + "/" + NormalizeSlashes(relPath))) {
                    count++;
                }
            }
        } while (FindNextFileA(hFind, &fd));

        FindClose(hFind);
    }

    bool Init() {
        Reload();
        return true;
    }

    void Reload() {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_overrideMap.clear();
        g_bundleCount = 0;
        g_movieCount = 0;
        g_audioCount = 0;

        std::string modDir = Config::GetModDirectory();
        g_translationsDir = modDir + "/translations";
        if (GetFileAttributesA(g_translationsDir.c_str()) == INVALID_FILE_ATTRIBUTES) {
            g_translationsDir = modDir;
        }
        std::string bundlesDir = g_translationsDir + "/bundles";
        std::string moviesDir  = g_translationsDir + "/movies";
        std::string audioDir   = g_translationsDir + "/audio";

        ScanDirectoryRecursive(bundlesDir, "", "bundles", g_bundleCount);
        ScanDirectoryRecursive(moviesDir, "", "movies", g_movieCount);
        ScanDirectoryRecursive(audioDir, "", "audio", g_audioCount);

        char buf[256];
        snprintf(buf, sizeof(buf), "[Bundle] Indexed %zu overrides (Bundles: %zu, Movies: %zu, Audio: %zu).",
                 g_overrideMap.size(), g_bundleCount, g_movieCount, g_audioCount);
        Logger::Log(buf);
    }

    bool HasOverride(const std::string& assetNameOrPath, std::string& outPath) {
        if (assetNameOrPath.empty()) return false;

        std::string norm = NormalizeSlashes(assetNameOrPath);
        std::string lower = ToLower(norm);

        std::lock_guard<std::mutex> lock(g_mutex);

        // 1. Direct query lookup
        auto it = g_overrideMap.find(lower);
        if (it != g_overrideMap.end()) {
            outPath = it->second;
            return true;
        }

        // 2. Filename query lookup
        size_t slash = lower.find_last_of('/');
        if (slash != std::string::npos) {
            std::string filename = lower.substr(slash + 1);
            it = g_overrideMap.find(filename);
            if (it != g_overrideMap.end()) {
                outPath = it->second;
                return true;
            }
        }

        return false;
    }

    bool IsCustomPath(const std::string& path) {
        if (path.empty()) return false;
        std::string transDirCopy;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_translationsDir.empty()) return false;
            transDirCopy = g_translationsDir;
        }
        std::string normPath = ToLower(NormalizeSlashes(path));
        std::string normTrans = ToLower(NormalizeSlashes(transDirCopy));
        return normPath.find(normTrans) != std::string::npos ||
               normPath.find("/daringtact/translations/") != std::string::npos ||
               normPath.find("/translations/") != std::string::npos;
    }

    size_t GetBundleCount() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_bundleCount;
    }

    size_t GetMovieCount() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_movieCount;
    }

    size_t GetAudioCount() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_audioCount;
    }
}
