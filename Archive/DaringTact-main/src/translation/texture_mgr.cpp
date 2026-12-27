#include "texture_mgr.h"
#include "config.h"
#include "json_utils.h"
#include "il2cpp/il2cpp_utils.h"
#include "hooks/bundle_hook.h"
#include "logger.h"
#include "platform.h"
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cctype>
#include <thread>
#include <atomic>
#include <filesystem>

namespace TextureHook {
    void ClearCache();
}

namespace TextureManager {
    static std::shared_mutex g_textureMutex;
    static std::unordered_map<std::string, void*> g_cachedTexturesByPath;
    static std::vector<uintptr_t> g_textureGCHandles;

    static std::shared_mutex g_replacementTexMutex;
    static std::unordered_set<void*> g_replacementTextures;

    void RegisterReplacementTexture(void* pTexture) {
        if (!pTexture) return;
        std::unique_lock<std::shared_mutex> lock(g_replacementTexMutex);
        g_replacementTextures.insert(pTexture);
    }

    bool IsReplacementTexture(void* pTexture) {
        if (!pTexture) return false;
        std::shared_lock<std::shared_mutex> lock(g_replacementTexMutex);
        return g_replacementTextures.find(pTexture) != g_replacementTextures.end();
    }

    static std::mutex g_rejectedReplacementsMutex;
    static std::unordered_set<std::string> g_rejectedReplacements;

    static void FreeTextureGCHandlesLocked() {
        if (Il2Cpp::il2cpp_gchandle_free) {
            for (uintptr_t handle : g_textureGCHandles) {
                if (handle != 0) {
                    Il2Cpp::il2cpp_gchandle_free(handle);
                }
            }
        }
        g_textureGCHandles.clear();
        g_cachedTexturesByPath.clear();
        {
            std::unique_lock<std::shared_mutex> lock(g_replacementTexMutex);
            g_replacementTextures.clear();
        }
    }

    static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_scopedAtlasReplacementPngs;
    static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_scopedAtlasReplacementJsons;
    static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_scopedTexture2dReplacementPngs;
    static std::unordered_map<std::string, std::string> g_atlasReplacementPngs;
    static std::unordered_map<std::string, std::string> g_atlasReplacementJsons;
    static std::unordered_map<std::string, std::string> g_texture2dReplacementPngs;
    static std::unordered_map<std::string, std::string> g_legacyReplacementPngs;
    static std::unordered_map<std::string, std::string> g_legacyReplacementJsons;

    struct BundleOriginInfo {
        ObjectIdentity identity;
        std::string bundleStem;
        std::string rawBundleName;
        uint32_t crc = 0;
        std::string manifestHash;
        bool isCustom = false;
    };

    static void AssignBundleMetadata(BundleOriginInfo& dst, const BundleOriginInfo& src) {
        dst.bundleStem = src.bundleStem;
        dst.rawBundleName = src.rawBundleName;
        dst.crc = src.crc;
        dst.manifestHash = src.manifestHash;
        dst.isCustom = src.isCustom;
    }

    static std::mutex g_bundleContextMutex;
    static std::unordered_map<void*, BundleOriginInfo> g_assetToBundle;
    static std::unordered_map<void*, BundleOriginInfo> g_bundlePtrToInfo;

    static void UpdateCachedBundleCrc(void* pAsset, const ObjectIdentity& id, uint32_t liveCrc, const std::string& mHash) {
        if (!pAsset || !id.IsValid()) return;
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto it = g_assetToBundle.find(pAsset);
        if (it != g_assetToBundle.end() && it->second.identity.Matches(id)) {
            if (liveCrc != 0) it->second.crc = liveCrc;
            if (!mHash.empty()) it->second.manifestHash = mHash;
        }
    }

    // Standard IEEE 802.3 CRC32 checksum
    static uint32_t ComputeCRC32(const uint8_t* data, size_t len) {
        if (!data || len == 0) return 0;
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < len; ++i) {
            crc ^= data[i];
            for (int k = 0; k < 8; ++k) {
                crc = (crc >> 1) ^ (0xEDB88320u & (-(int)(crc & 1)));
            }
        }
        return ~crc;
    }

    static uint32_t ManifestHashToCRC(const std::string& mHash) {
        if (mHash.empty()) return 0;
        try {
            uint64_t val = std::strtoull(mHash.c_str(), nullptr, 16);
            uint32_t crc = (uint32_t)(val ^ (val >> 32));
            if (crc == 0) crc = (uint32_t)val;
            return (crc != 0) ? crc : 1;
        } catch (...) {
            return 0;
        }
    }

    struct ManifestCacheEntry {
        std::string hash;
        std::string matchedKey;
    };

    struct AssetManagerApi {
        bool resolved = false;
        const MethodInfo* miGetAssetManager = nullptr;
        void* (*fnGetAssetManager)(const void* method) = nullptr;

        const MethodInfo* miGetLoaded = nullptr;
        bool (*fnGetLoaded)(void* thisPtr, const void* method) = nullptr;

        const MethodInfo* miIsExistInManifest = nullptr;
        bool (*fnIsExistInManifest)(void* thisPtr, Il2CppString* assetName, const void* method) = nullptr;

        const MethodInfo* miGetAssetHandle = nullptr;
        void* (*fnGetAssetHandle)(void* thisPtr, Il2CppString* assetName, bool isWarning, const void* method) = nullptr;

        const MethodInfo* miHandleGetName = nullptr;
        Il2CppString* (*fnHandleGetName)(void* thisPtr, const void* method) = nullptr;

        const MethodInfo* miHandleIsValidXXhash64 = nullptr;
        bool (*fnHandleIsValidXXhash64)(void* thisPtr, const void* method) = nullptr;

        const MethodInfo* miHandleGetXXHash64String = nullptr;
        Il2CppString* (*fnHandleGetXXHash64String)(void* thisPtr, const void* method) = nullptr;

        const MethodInfo* miHandleGetMd5 = nullptr;
        Il2CppString* (*fnHandleGetMd5)(void* thisPtr, const void* method) = nullptr;

        const MethodInfo* miHandleGetDataHashFromDB = nullptr;
        Il2CppString* (*fnHandleGetDataHashFromDB)(void* thisPtr, const void* method) = nullptr;
    };

    static std::mutex g_manifestDbMutex;
    static std::unordered_map<std::string, ManifestCacheEntry> g_manifestHashCache;
    static AssetManagerApi g_assetMgrApi;

    template <typename FnType>
    static bool ResolveMethodSlot(Il2CppClass* klass, const char* name, int argCount, const MethodInfo*& outMi, FnType& outFn) {
        if (!klass || !Il2Cpp::il2cpp_class_get_method_from_name || !Il2Cpp::il2cpp_method_get_pointer) return false;
        const MethodInfo* mi = Il2Cpp::il2cpp_class_get_method_from_name(klass, name, argCount);
        if (!mi) return false;
        void* ptr = Il2Cpp::il2cpp_method_get_pointer(mi);
        if (!ptr) return false;
        outMi = mi;
        outFn = (FnType)ptr;
        return true;
    }

    static void EnsureAssetManagerApi() {
        if (g_assetMgrApi.resolved) return;

        Il2CppClass* assetMgrKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Cute", "AssetManager");
        Il2CppClass* assetHandleKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Cute", "AssetHandle");
        if (!assetMgrKlass || !assetHandleKlass) return;

        g_assetMgrApi.resolved = true;

        Il2CppClass* toolboxKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Cute", "Toolbox");
        if (toolboxKlass) {
            ResolveMethodSlot(toolboxKlass, "get_AssetManager", 0, g_assetMgrApi.miGetAssetManager, g_assetMgrApi.fnGetAssetManager);
        }

        ResolveMethodSlot(assetMgrKlass, "get_loaded", 0, g_assetMgrApi.miGetLoaded, g_assetMgrApi.fnGetLoaded);
        ResolveMethodSlot(assetMgrKlass, "IsExistInManifest", 1, g_assetMgrApi.miIsExistInManifest, g_assetMgrApi.fnIsExistInManifest);
        ResolveMethodSlot(assetMgrKlass, "GetAssetHandle", 2, g_assetMgrApi.miGetAssetHandle, g_assetMgrApi.fnGetAssetHandle);

        ResolveMethodSlot(assetHandleKlass, "get_name", 0, g_assetMgrApi.miHandleGetName, g_assetMgrApi.fnHandleGetName);
        ResolveMethodSlot(assetHandleKlass, "get_IsValidXXhash64", 0, g_assetMgrApi.miHandleIsValidXXhash64, g_assetMgrApi.fnHandleIsValidXXhash64);
        ResolveMethodSlot(assetHandleKlass, "get_XXHash64String", 0, g_assetMgrApi.miHandleGetXXHash64String, g_assetMgrApi.fnHandleGetXXHash64String);
        ResolveMethodSlot(assetHandleKlass, "get_Md5", 0, g_assetMgrApi.miHandleGetMd5, g_assetMgrApi.fnHandleGetMd5);
        ResolveMethodSlot(assetHandleKlass, "get_DataHashFromDB", 0, g_assetMgrApi.miHandleGetDataHashFromDB, g_assetMgrApi.fnHandleGetDataHashFromDB);

        if (g_assetMgrApi.fnGetAssetHandle) {
            Logger::Log("[Texture] Resolved Cute.AssetManager.GetAssetHandle / AssetHandle manifest lookup API.");
        } else {
            Logger::Log("[Texture] Warning: Failed to resolve Cute.AssetManager.GetAssetHandle.");
        }
    }

    static std::string ExtractHashFromAssetHandle(void* handle, std::string& outName) {
        outName.clear();
        if (!handle) return "";

        if (g_assetMgrApi.fnHandleGetName) {
            Il2CppString* nameStr = g_assetMgrApi.fnHandleGetName(handle, g_assetMgrApi.miHandleGetName);
            if (nameStr) outName = Il2CppUtils::Il2CppStringToUtf8(nameStr);
        }

        std::string hash;
        if (g_assetMgrApi.fnHandleIsValidXXhash64 &&
            g_assetMgrApi.fnHandleGetXXHash64String &&
            g_assetMgrApi.fnHandleIsValidXXhash64(handle, g_assetMgrApi.miHandleIsValidXXhash64)) {
            Il2CppString* xxStr = g_assetMgrApi.fnHandleGetXXHash64String(handle, g_assetMgrApi.miHandleGetXXHash64String);
            if (xxStr) hash = Il2CppUtils::Il2CppStringToUtf8(xxStr);
        }
        if (hash.empty() && g_assetMgrApi.fnHandleGetMd5) {
            Il2CppString* md5Str = g_assetMgrApi.fnHandleGetMd5(handle, g_assetMgrApi.miHandleGetMd5);
            if (md5Str) hash = Il2CppUtils::Il2CppStringToUtf8(md5Str);
        }
        if (hash.empty() && g_assetMgrApi.fnHandleGetDataHashFromDB) {
            Il2CppString* dbStr = g_assetMgrApi.fnHandleGetDataHashFromDB(handle, g_assetMgrApi.miHandleGetDataHashFromDB);
            if (dbStr) hash = Il2CppUtils::Il2CppStringToUtf8(dbStr);
        }
        return hash;
    }

    static std::string QueryManifestHash(const std::string& manifestKey, std::string* pOutMatchedKey = nullptr) {
        if (pOutMatchedKey) pOutMatchedKey->clear();
        if (manifestKey.empty()) return "";
        {
            std::lock_guard<std::mutex> lock(g_manifestDbMutex);
            auto it = g_manifestHashCache.find(manifestKey);
            if (it != g_manifestHashCache.end()) {
                if (pOutMatchedKey) *pOutMatchedKey = it->second.matchedKey;
                return it->second.hash;
            }
        }

        EnsureAssetManagerApi();
        if (!g_assetMgrApi.fnGetAssetHandle) {
            return "";
        }

        void* assetMgr = BundleHook::GetAssetManagerInstance();
        if (!assetMgr && g_assetMgrApi.fnGetAssetManager) {
            assetMgr = g_assetMgrApi.fnGetAssetManager(g_assetMgrApi.miGetAssetManager);
        }
        if (!assetMgr) {
            return "";
        }
        if (g_assetMgrApi.fnGetLoaded && !g_assetMgrApi.fnGetLoaded(assetMgr, g_assetMgrApi.miGetLoaded)) {
            return "";
        }

        std::string lowerKey = manifestKey;
        for (char& c : lowerKey) c = (char)std::tolower((unsigned char)c);

        std::vector<std::string> candidates;
        auto addCandidate = [&](const std::string& cand) {
            if (cand.empty()) return;
            for (const auto& existing : candidates) {
                if (existing == cand) return;
            }
            candidates.push_back(cand);
        };

        addCandidate(manifestKey);
        addCandidate(lowerKey);
        if (lowerKey.find('/') == std::string::npos) {
            addCandidate("a/" + lowerKey + ".unity3d");
            size_t u = lowerKey.find('_');
            if (u != std::string::npos && u > 0) {
                std::string prefix = lowerKey.substr(0, u);
                addCandidate("a/" + prefix + "_" + lowerKey + ".unity3d");
            }
            addCandidate("a/event_" + lowerKey + ".unity3d");
            addCandidate("a/icon_" + lowerKey + ".unity3d");
            addCandidate("a/comic_" + lowerKey + ".unity3d");
            addCandidate("a/banner_" + lowerKey + ".unity3d");
            addCandidate("a/bg_" + lowerKey + ".unity3d");
            addCandidate("a/atlasngui_" + lowerKey + ".unity3d");
            addCandidate("a/unit_" + lowerKey + ".unity3d");
            addCandidate("a/bdl_" + lowerKey + ".unity3d");
            addCandidate("a/parts" + lowerKey + ".unity3d");
            addCandidate("a/" + lowerKey);

            // Fallback for additive NGUI atlases (e.g. AtlasQuestMapBase_Additive) whose shared texture lives in the base atlasngui_* bundle
            const std::string additiveSuffix = "_additive";
            if (lowerKey.size() > additiveSuffix.size() &&
                lowerKey.rfind(additiveSuffix) == lowerKey.size() - additiveSuffix.size()) {
                std::string baseLower = lowerKey.substr(0, lowerKey.size() - additiveSuffix.size());
                addCandidate("a/atlasngui_" + baseLower + ".unity3d");
                addCandidate("a/" + baseLower + ".unity3d");
            }
        }

        std::string resultHash;
        std::string matchedKey;
        for (const std::string& cand : candidates) {
            Il2CppString* sCand = Il2CppUtils::Utf8ToIl2CppString(cand);
            if (!sCand) continue;
            if (g_assetMgrApi.fnIsExistInManifest && !g_assetMgrApi.fnIsExistInManifest(assetMgr, sCand, g_assetMgrApi.miIsExistInManifest)) {
                continue;
            }
            void* handle = g_assetMgrApi.fnGetAssetHandle(assetMgr, sCand, false /* isWarning */, g_assetMgrApi.miGetAssetHandle);
            if (!handle) continue;

            std::string handleName;
            resultHash = ExtractHashFromAssetHandle(handle, handleName);
            matchedKey = !handleName.empty() ? handleName : cand;
            if (!resultHash.empty()) {
                break;
            }
        }

        {
            std::lock_guard<std::mutex> lock(g_manifestDbMutex);
            ManifestCacheEntry entry{ resultHash, matchedKey };
            g_manifestHashCache[manifestKey] = entry;
            if (!resultHash.empty() && !matchedKey.empty()) {
                g_manifestHashCache[matchedKey] = entry;
            }
        }
        if (pOutMatchedKey) *pOutMatchedKey = matchedKey;
        return resultHash;
    }

    static std::string CleanBundleName(const std::string& pathOrName) {
        if (pathOrName.empty()) return "";
        std::string s = pathOrName;
        for (char& c : s) {
            if (c == '\\') c = '/';
        }
        const char* knownPrefixes[] = { "/a/", "/m/", "/s/", "/v/", "/b/", "/manifest/" };
        for (const char* kp : knownPrefixes) {
            size_t pos = s.find(kp);
            if (pos != std::string::npos) {
                return s.substr(pos + 1);
            }
        }
        if (s.rfind("a/", 0) == 0 || s.rfind("m/", 0) == 0 || s.rfind("s/", 0) == 0 || s.rfind("v/", 0) == 0 || s.rfind("b/", 0) == 0 || s.rfind("manifest/", 0) == 0) {
            return s;
        }
        size_t lastSlash = s.rfind('/');
        if (lastSlash != std::string::npos) {
            return s.substr(lastSlash + 1);
        }
        return s;
    }

    static std::string ExtractBundleStem(const std::string& pathOrName) {
        std::string s = CleanBundleName(pathOrName);
        if (s.empty()) return "";
        if (s.rfind("./", 0) == 0) s = s.substr(2);
        size_t dot = s.rfind('.');
        if (dot != std::string::npos) {
            std::string ext = s.substr(dot);
            for (char& c : ext) c = (char)tolower((unsigned char)c);
            if (ext == ".unity3d" || ext == ".bundle" || ext == ".unity" || ext == ".assetbundle" || ext == ".acb" || ext == ".awb" || ext == ".usm") {
                s = s.substr(0, dot);
            }
        }
        if (s.rfind("a/", 0) == 0 || s.rfind("m/", 0) == 0 || s.rfind("s/", 0) == 0 || s.rfind("v/", 0) == 0 || s.rfind("b/", 0) == 0) {
            s = s.substr(2);
        } else if (s.rfind("manifest/", 0) == 0) {
            s = s.substr(9);
        }
        size_t lastSlash = s.rfind('/');
        if (lastSlash != std::string::npos) {
            s = s.substr(lastSlash + 1);
        }
        for (char& c : s) {
            if (c == '/' || c == ':' || c == ' ') c = '_';
            else c = (char)tolower((unsigned char)c);
        }
        return s;
    }

    static std::mutex g_cacheMapMutex;
    static std::unordered_map<std::string, std::string> g_cachePathToLogical;
    static std::unordered_map<std::string, std::string> g_cacheHashToLogical;

    static std::string NormalizePath(const std::string& path) {
        std::string s = path;
        for (char& c : s) {
            if (c == '\\') c = '/';
        }
        return s;
    }

    static bool IsHashedBundleStem(const std::string& stem) {
        if (stem.length() != 40) return false;
        for (char c : stem) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                return false;
            }
        }
        return true;
    }

    void RegisterCachePathMapping(const std::string& fullPath, const std::string& logicalName) {
        if (fullPath.empty() || logicalName.empty()) return;
        std::lock_guard<std::mutex> lock(g_cacheMapMutex);
        g_cachePathToLogical[fullPath] = logicalName;
        std::string norm = NormalizePath(fullPath);
        g_cachePathToLogical[norm] = logicalName;
        size_t lastSlash = norm.rfind('/');
        if (lastSlash != std::string::npos && lastSlash + 1 < norm.size()) {
            std::string base = norm.substr(lastSlash + 1);
            g_cacheHashToLogical[base] = logicalName;
            g_cacheHashToLogical["a/" + base] = logicalName;
        }
    }

    void RegisterCacheHashMapping(const std::string& hash, const std::string& logicalName) {
        if (hash.empty() || logicalName.empty()) return;
        std::lock_guard<std::mutex> lock(g_cacheMapMutex);
        g_cacheHashToLogical[hash] = logicalName;
        g_cacheHashToLogical["a/" + hash] = logicalName;
    }

    std::string ResolveLogicalBundleName(const std::string& pathOrHash) {
        if (pathOrHash.empty()) return "";
        std::lock_guard<std::mutex> lock(g_cacheMapMutex);
        auto it = g_cachePathToLogical.find(pathOrHash);
        if (it != g_cachePathToLogical.end()) return it->second;

        std::string norm = NormalizePath(pathOrHash);
        it = g_cachePathToLogical.find(norm);
        if (it != g_cachePathToLogical.end()) return it->second;

        auto itH = g_cacheHashToLogical.find(pathOrHash);
        if (itH != g_cacheHashToLogical.end()) return itH->second;

        itH = g_cacheHashToLogical.find(norm);
        if (itH != g_cacheHashToLogical.end()) return itH->second;

        size_t lastSlash = norm.rfind('/');
        if (lastSlash != std::string::npos && lastSlash + 1 < norm.size()) {
            std::string base = norm.substr(lastSlash + 1);
            itH = g_cacheHashToLogical.find(base);
            if (itH != g_cacheHashToLogical.end()) return itH->second;
        }
        return "";
    }

    void RegisterAssetBundle(void* pAssetBundle, const std::string& bundleName, uint32_t crc, bool isCustom) {
        if (!pAssetBundle || bundleName.empty()) return;
        ObjectIdentity bundleId = GetObjectIdentity(pAssetBundle);
        if (!bundleId.IsValid()) return;
        std::string resolved = ResolveLogicalBundleName(bundleName);
        std::string effectiveName = !resolved.empty() ? resolved : bundleName;
        std::string stem = ExtractBundleStem(effectiveName);
        std::string cleanName = CleanBundleName(effectiveName);
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto& info = g_bundlePtrToInfo[pAssetBundle];
        bool sameObj = info.identity.Matches(bundleId);
        info.identity = bundleId;
        info.bundleStem = stem;
        info.rawBundleName = cleanName;
        info.isCustom = isCustom;
        if (!sameObj) {
            info.crc = crc;
            info.manifestHash.clear();
        } else if (crc != 0 || info.crc == 0) {
            info.crc = crc;
        }
    }

    void UnregisterAssetBundle(void* pAssetBundle) {
        if (!pAssetBundle) return;
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        g_bundlePtrToInfo.erase(pAssetBundle);
    }

    void RegisterAssetOrigin(void* pAsset, const std::string& bundleName, uint32_t crc, bool isCustom) {
        if (!pAsset || bundleName.empty()) return;
        ObjectIdentity assetId = GetObjectIdentity(pAsset);
        if (!assetId.IsValid()) return;
        std::string resolved = ResolveLogicalBundleName(bundleName);
        std::string effectiveName = !resolved.empty() ? resolved : bundleName;
        std::string stem = ExtractBundleStem(effectiveName);
        std::string cleanName = CleanBundleName(effectiveName);
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto& info = g_assetToBundle[pAsset];
        bool sameObj = info.identity.Matches(assetId);
        info.identity = assetId;
        info.bundleStem = stem;
        info.rawBundleName = cleanName;
        info.isCustom = isCustom;
        if (!sameObj) {
            info.crc = crc;
            info.manifestHash.clear();
        } else if (crc != 0 || info.crc == 0) {
            info.crc = crc;
        }
    }

    void RegisterAssetOriginFromBundle(void* pAsset, void* pAssetBundle) {
        if (!pAsset || !pAssetBundle) return;
        ObjectIdentity assetId = GetObjectIdentity(pAsset);
        ObjectIdentity bundleId = GetObjectIdentity(pAssetBundle);
        if (!assetId.IsValid() || !bundleId.IsValid()) return;
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto it = g_bundlePtrToInfo.find(pAssetBundle);
        if (it != g_bundlePtrToInfo.end()) {
            if (!it->second.identity.Matches(bundleId)) {
                g_bundlePtrToInfo.erase(it);
                return;
            }
            auto& dst = g_assetToBundle[pAsset];
            dst.identity = assetId;
            AssignBundleMetadata(dst, it->second);
        }
    }

    void InheritOrigin(void* pParent, void* pChild) {
        if (!pParent || !pChild || pParent == pChild) return;
        ObjectIdentity parentId = GetObjectIdentity(pParent);
        ObjectIdentity childId = GetObjectIdentity(pChild);
        if (!parentId.IsValid() || !childId.IsValid()) return;
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto it = g_assetToBundle.find(pParent);
        if (it == g_assetToBundle.end()) return;
        if (!it->second.identity.Matches(parentId)) {
            g_assetToBundle.erase(it);
            return;
        }
        if (it->second.bundleStem.empty()) return;

        auto itChild = g_assetToBundle.find(pChild);
        if (itChild != g_assetToBundle.end()) {
            if (itChild->second.identity.Matches(childId) && !itChild->second.bundleStem.empty()) {
                return; // Keep existing valid live origin
            }
        }
        auto& childInfo = g_assetToBundle[pChild];
        childInfo.identity = childId;
        AssignBundleMetadata(childInfo, it->second);
    }

    std::string GetAssetBundleScope(void* pAsset, uint32_t* pOutCrc) {
        if (pOutCrc) *pOutCrc = 0;
        if (!pAsset) return "";
        ObjectIdentity assetId = GetObjectIdentity(pAsset);
        if (!assetId.IsValid()) return "";
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto it = g_assetToBundle.find(pAsset);
        if (it != g_assetToBundle.end()) {
            if (!it->second.identity.Matches(assetId)) {
                g_assetToBundle.erase(it);
                return "";
            }
            if (pOutCrc) *pOutCrc = it->second.crc;
            return it->second.bundleStem;
        }
        return "";
    }

    std::string GetAssetBundleInfo(void* pAsset, std::string* pOutRawName, uint32_t* pOutCrc, bool* pOutIsCustom) {
        if (pOutRawName) pOutRawName->clear();
        if (pOutCrc) *pOutCrc = 0;
        if (pOutIsCustom) *pOutIsCustom = false;
        if (!pAsset) return "";
        ObjectIdentity assetId = GetObjectIdentity(pAsset);
        if (!assetId.IsValid()) return "";
        std::lock_guard<std::mutex> lock(g_bundleContextMutex);
        auto it = g_assetToBundle.find(pAsset);
        if (it != g_assetToBundle.end()) {
            if (!it->second.identity.Matches(assetId)) {
                g_assetToBundle.erase(it);
                return "";
            }
            if (pOutRawName) *pOutRawName = it->second.rawBundleName;
            if (pOutCrc) *pOutCrc = it->second.crc;
            if (pOutIsCustom) *pOutIsCustom = it->second.isCustom;
            return it->second.bundleStem;
        }
        return "";
    }

    std::string DeduceAssetBundleInfo(void* pAsset, const std::string& assetName, std::string* pOutRawName, uint32_t* pOutCrc, bool* pOutIsCustom) {
        if (pOutRawName) pOutRawName->clear();
        if (pOutCrc) *pOutCrc = 0;
        if (pOutIsCustom) *pOutIsCustom = false;

        std::string lower = assetName;
        for (char& c : lower) c = (char)tolower((unsigned char)c);

        ObjectIdentity assetId;
        if (pAsset) {
            assetId = GetObjectIdentity(pAsset);
        }

        // 1. Direct registration lookup (validated against ObjectIdentity to prevent GC pointer reuse)
        if (pAsset && assetId.IsValid()) {
            std::lock_guard<std::mutex> lock(g_bundleContextMutex);
            auto it = g_assetToBundle.find(pAsset);
            if (it != g_assetToBundle.end()) {
                if (!it->second.identity.Matches(assetId)) {
                    g_assetToBundle.erase(it);
                } else if (!it->second.bundleStem.empty()) {
                    // Built-in atlases (AtlasPrein, AtlasTitle) must never inherit an unrelated AssetBundle stem
                    bool incompatibleBuiltin =
                        (!it->second.isCustom && lower == "atlasprein" && it->second.bundleStem != "prein") ||
                        (!it->second.isCustom && lower == "atlastitle" && it->second.bundleStem != "title");
                    if (!incompatibleBuiltin) {
                        if (IsHashedBundleStem(it->second.bundleStem)) {
                            std::string res = ResolveLogicalBundleName(it->second.bundleStem);
                            if (res.empty()) res = ResolveLogicalBundleName(it->second.rawBundleName);
                            if (!res.empty()) {
                                it->second.rawBundleName = res;
                                it->second.bundleStem = ExtractBundleStem(res);
                            } else if (!assetName.empty()) {
                                std::string matchedManifestKey;
                                std::string mHash = QueryManifestHash(assetName, &matchedManifestKey);
                                if (!matchedManifestKey.empty()) {
                                    it->second.rawBundleName = matchedManifestKey;
                                    it->second.bundleStem = ExtractBundleStem(matchedManifestKey);
                                    it->second.manifestHash = mHash;
                                    it->second.crc = ManifestHashToCRC(mHash);
                                }
                            }
                        }
                        if (!IsHashedBundleStem(it->second.bundleStem)) {
                            if (it->second.crc == 0 && !it->second.rawBundleName.empty()) {
                                std::string mHash = QueryManifestHash(it->second.rawBundleName);
                                if (!mHash.empty()) {
                                    it->second.crc = ManifestHashToCRC(mHash);
                                    it->second.manifestHash = mHash;
                                }
                            }
                            if (pOutRawName) *pOutRawName = it->second.rawBundleName;
                            if (pOutCrc) *pOutCrc = it->second.crc;
                            if (pOutIsCustom) *pOutIsCustom = it->second.isCustom;
                            return it->second.bundleStem;
                        }
                    }
                }
            }
        }

        // 2. Deduction heuristic based on assetName
        if (assetName.empty()) return "";

        std::string deducedStem;
        std::string deducedRaw;
        uint32_t deducedCrc = 0;
        std::string mHash;
        std::string matchedManifestKey;

        if (lower == "atlasprein") {
            deducedStem = "prein";
            deducedRaw = "prein.unity3d";
        } else if (lower == "atlastitle") {
            deducedStem = "title";
            deducedRaw = "title.unity3d";
        } else {
            mHash = QueryManifestHash(assetName, &matchedManifestKey);
            if (!mHash.empty()) {
                deducedStem = ExtractBundleStem(!matchedManifestKey.empty() ? matchedManifestKey : assetName);
                deducedRaw = !matchedManifestKey.empty() ? matchedManifestKey : assetName;
                deducedCrc = ManifestHashToCRC(mHash);
            } else if (lower.rfind("atlas", 0) == 0) {
                deducedStem = "atlasngui_" + lower;
                deducedRaw = "a/atlasngui_" + lower + ".unity3d";
            } else {
                deducedStem = ExtractBundleStem(assetName);
                deducedRaw = assetName;
            }
        }

        if (!deducedStem.empty()) {
            if (pAsset && assetId.IsValid()) {
                std::lock_guard<std::mutex> lock(g_bundleContextMutex);
                auto& info = g_assetToBundle[pAsset];
                info.identity = assetId;
                info.bundleStem = deducedStem;
                info.rawBundleName = deducedRaw;
                info.crc = deducedCrc;
                info.manifestHash = mHash;
                info.isCustom = false;
            }
            if (pOutRawName) *pOutRawName = deducedRaw;
            if (pOutCrc) *pOutCrc = deducedCrc;
            if (pOutIsCustom) *pOutIsCustom = false;
            return deducedStem;
        }

        return "";
    }

    static std::mutex g_dumpStateMutex;
    static std::unordered_set<std::string> g_dumpedAtlasTextures;
    static std::unordered_set<std::string> g_dumpedTexture2DTextures;
    static std::unordered_set<std::string> g_dumpedAtlasJsons;

    static std::string ResolveSubdir(const std::string& parent, const std::string& preferred, const std::vector<std::string>& aliases) {
        for (const auto& alias : aliases) {
            std::string cand = parent + "/" + alias;
            DWORD attr = GetFileAttributesA(cand.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                return cand;
            }
        }
        return parent + "/" + preferred;
    }

    static std::string GetDumpedTextureAtlasDir() {
        std::string base = Config::GetDumpsDirectory();
        std::string dumpedTex = ResolveSubdir(base, "dumped_textures", { "dumped_textures", "Dumped_Textures", "dumped_texture", "Dumped_Texture" });
        return ResolveSubdir(dumpedTex, "Atlas", { "Atlas", "atlas" });
    }

    static std::string GetDumpedTexture2DDir() {
        std::string base = Config::GetDumpsDirectory();
        std::string dumpedTex = ResolveSubdir(base, "dumped_textures", { "dumped_textures", "Dumped_Textures", "dumped_texture", "Dumped_Texture" });
        return ResolveSubdir(dumpedTex, "Texture2D", { "Texture2D", "texture2d", "Texture2d", "textures2d" });
    }

    static std::mutex g_knownAtlasMutex;
    static std::unordered_set<std::string> g_knownAtlasNames;
    static std::unordered_map<void*, ObjectIdentity> g_knownAtlasTextures;

    void RegisterAtlas(const std::string& name, void* pTexture) {
        ObjectIdentity texId;
        if (pTexture) {
            texId = GetObjectIdentity(pTexture);
        }
        std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
        if (!name.empty()) {
            std::string lower = name;
            for (char& c : lower) c = (char)tolower((unsigned char)c);
            g_knownAtlasNames.insert(lower);
        }
        if (pTexture && texId.IsValid()) {
            g_knownAtlasTextures[pTexture] = texId;
        }
    }

    bool IsAtlas(const std::string& name, void* pTexture) {
        if (pTexture) {
            ObjectIdentity texId = GetObjectIdentity(pTexture);
            std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
            auto it = g_knownAtlasTextures.find(pTexture);
            if (it != g_knownAtlasTextures.end()) {
                if (it->second.Matches(texId)) {
                    return true;
                }
                g_knownAtlasTextures.erase(it);
            }
        }

        if (!name.empty()) {
            std::string lower = name;
            for (char& c : lower) c = (char)tolower((unsigned char)c);
            {
                std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
                if (g_knownAtlasNames.find(lower) != g_knownAtlasNames.end()) {
                    return true;
                }
            }

            if (lower.rfind("atlas", 0) == 0) {
                return true;
            }

            {
                std::shared_lock<std::shared_mutex> lock(g_textureMutex);
                if (g_atlasReplacementPngs.find(name) != g_atlasReplacementPngs.end() ||
                    g_atlasReplacementJsons.find(name) != g_atlasReplacementJsons.end()) {
                    return true;
                }
            }
            {
                std::lock_guard<std::mutex> lock(g_dumpStateMutex);
                if (g_dumpedAtlasTextures.find(name) != g_dumpedAtlasTextures.end() ||
                    g_dumpedAtlasJsons.find(name) != g_dumpedAtlasJsons.end()) {
                    return true;
                }
            }
        }

        return false;
    }

    struct PendingDump {
        std::string path;
        std::vector<uint8_t> data;
    };

    struct DumpWorkerState {
        std::mutex mtx;
        std::condition_variable wakeCv;
        std::condition_variable doneCv;
        std::vector<PendingDump> queue;
        bool started = false;
        bool stop = false;
        bool exited = true;
    };

    static DumpWorkerState& GetDumpWorkerState() {
        static DumpWorkerState* s_state = new DumpWorkerState();
        return *s_state;
    }

    // Unity / ImageConversion function pointers (IL2CPP x64 calling convention includes trailing MethodInfo*)
    typedef void (*Texture2DCtorFn)(void* tex, int32_t width, int32_t height, const void* method);
    typedef bool (*LoadImage2Fn)(void* tex, void* byteArray, const void* method);
    typedef bool (*LoadImage3Fn)(void* tex, void* byteArray, bool markNonReadable, const void* method);
    typedef void* (*EncodeToPNGFn)(void* tex, const void* method);
    typedef bool (*IsReadableFn)(void* tex, const void* method);
    typedef int32_t (*TextureGetIntFn)(void* tex, const void* method);
    typedef void (*SetObjectNameFn)(void* obj, Il2CppString* name, const void* method);
    typedef void (*SetHideFlagsFn)(void* obj, int32_t flags, const void* method);
    typedef void (*DontDestroyOnLoadFn)(void* target, const void* method);
    typedef void* (*GetTemporaryRTFn)(int32_t width, int32_t height, int32_t depthBuffer, const void* method);
    typedef void (*ReleaseTemporaryRTFn)(void* temp, const void* method);
    typedef void* (*GetActiveRTFn)(const void* method);
    typedef void (*SetActiveRTFn)(void* value, const void* method);
    typedef void (*GraphicsBlitFn)(void* source, void* dest, const void* method);
    typedef void (*DestroyObjectFn)(void* obj, const void* method);
    typedef void (*ApplyTextureFn)(void* tex, bool updateMipmaps, bool makeNoLongerReadable, const void* method);
    typedef void (*MarkSpriteListAsChangedFn)(void* atlas, const void* method);
    typedef void* (*UIAtlasGetSpriteListFn)(void* atlas, const void* method);
    typedef void (*UIAtlasMarkAsChangedFn)(void* atlas, const void* method);

    struct RectF {
        float x, y, width, height;
    };
    typedef void (*ReadPixelsFn)(void* tex, RectF source, int32_t destX, int32_t destY, const void* method);

    static Texture2DCtorFn pTexture2DCtor = nullptr;
    static LoadImage2Fn pLoadImage2 = nullptr;
    static LoadImage3Fn pLoadImage3 = nullptr;
    static EncodeToPNGFn pEncodeToPNG = nullptr;
    static IsReadableFn pIsReadable = nullptr;
    static TextureGetIntFn pGetWidth = nullptr;
    static TextureGetIntFn pGetHeight = nullptr;
    static SetObjectNameFn pSetObjectName = nullptr;
    static SetHideFlagsFn pSetHideFlags = nullptr;
    static DontDestroyOnLoadFn pDontDestroyOnLoad = nullptr;
    static GetTemporaryRTFn pGetTemporaryRT = nullptr;
    static ReleaseTemporaryRTFn pReleaseTemporaryRT = nullptr;
    static GetActiveRTFn pGetActiveRT = nullptr;
    static SetActiveRTFn pSetActiveRT = nullptr;
    static GraphicsBlitFn pGraphicsBlit = nullptr;
    static DestroyObjectFn pDestroyObject = nullptr;
    static ReadPixelsFn pReadPixels = nullptr;
    static ApplyTextureFn pApplyTexture = nullptr;
    static MarkSpriteListAsChangedFn pMarkSpriteListAsChanged = nullptr;
    static UIAtlasGetSpriteListFn pAtlasGetSpriteList = nullptr;
    static UIAtlasMarkAsChangedFn pAtlasMarkAsChanged = nullptr;

    static size_t s_off_spd_name = 0x10;
    static size_t s_off_spd_x = 0x18;
    static size_t s_off_spd_y = 0x1C;
    static size_t s_off_spd_w = 0x20;
    static size_t s_off_spd_h = 0x24;
    static size_t s_off_spd_bl = 0x28;
    static size_t s_off_spd_br = 0x2C;
    static size_t s_off_spd_bt = 0x30;
    static size_t s_off_spd_bb = 0x34;
    static size_t s_off_spd_pl = 0x38;
    static size_t s_off_spd_pr = 0x3C;
    static size_t s_off_spd_pt = 0x40;
    static size_t s_off_spd_pb = 0x44;

    static Il2CppClass* s_tex2dClass = nullptr;
    static Il2CppClass* s_byteClass = nullptr;

    // Pure C SEH helper functions (strictly no C++ objects with destructors)
    static void* SafeCallEncodeToPNG(EncodeToPNGFn fn, void* tex) {
        __try {
            return fn ? fn(tex, nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeCallIsReadable(IsReadableFn fn, void* tex) {
        __try {
            return fn ? fn(tex, nullptr) : false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static int32_t SafeCallGetInt(TextureGetIntFn fn, void* tex) {
        __try {
            return fn ? fn(tex, nullptr) : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    static void* SafeCallGetTempRT(GetTemporaryRTFn fn, int32_t w, int32_t h) {
        __try {
            return fn ? fn(w, h, 0, nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void SafeCallBlit(GraphicsBlitFn fn, void* src, void* dst) {
        __try {
            if (fn) fn(src, dst, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void* SafeCallGetActiveRT(GetActiveRTFn fn) {
        __try {
            return fn ? fn(nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void SafeCallSetActiveRT(SetActiveRTFn fn, void* rt) {
        __try {
            if (fn) fn(rt, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallReleaseTempRT(ReleaseTemporaryRTFn fn, void* rt) {
        __try {
            if (fn) fn(rt, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallReadPixels(ReadPixelsFn fn, void* tex, float w, float h) {
        __try {
            RectF r = { 0.0f, 0.0f, w, h };
            if (fn) fn(tex, r, 0, 0, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallApply(ApplyTextureFn fn, void* tex) {
        __try {
            if (fn) fn(tex, false, false, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallDestroy(DestroyObjectFn fn, void* obj) {
        __try {
            if (fn) fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallTexCtor(Texture2DCtorFn fn, void* tex, int32_t w, int32_t h) {
        __try {
            if (fn) fn(tex, w, h, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static bool SafeCallLoadImage2(LoadImage2Fn fn, void* tex, void* bytes) {
        __try {
            return fn ? fn(tex, bytes, nullptr) : false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeCallLoadImage3(LoadImage3Fn fn, void* tex, void* bytes) {
        __try {
            return fn ? fn(tex, bytes, false, nullptr) : false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void SafeCallSetObjectName(SetObjectNameFn fn, void* obj, Il2CppString* name) {
        __try {
            if (fn) fn(obj, name, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallSetHideFlags(SetHideFlagsFn fn, void* obj, int32_t flags) {
        __try {
            if (fn && obj) fn(obj, flags, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallDontDestroyOnLoad(DontDestroyOnLoadFn fn, void* obj) {
        __try {
            if (fn && obj) fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    bool IsObjectAlive(void* obj) {
        if (!obj) return false;
        void* cachedPtr = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + 0x10), &cachedPtr)) return false;
        return cachedPtr != nullptr;
    }

    typedef int32_t (*GetInstanceIDFn)(void* obj, const void* method);
    static GetInstanceIDFn pGetInstanceID = nullptr;

    static int32_t SafeCallGetInstanceID(GetInstanceIDFn fn, void* obj) {
        __try {
            return (fn && obj) ? fn(obj, nullptr) : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    ObjectIdentity GetObjectIdentity(void* obj) {
        ObjectIdentity id;
        if (!obj) return id;
        void* klass = nullptr;
        void* cachedPtr = nullptr;
        if (!SafeReadPtr(obj, &klass) || !klass) return id;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + 0x10), &cachedPtr) || !cachedPtr) return id;
        if (!pGetInstanceID) {
            pGetInstanceID = (GetInstanceIDFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "GetInstanceID", 0);
        }
        id.klass = klass;
        id.cachedPtr = cachedPtr;
        id.instanceId = SafeCallGetInstanceID(pGetInstanceID, obj);
        return id;
    }

    bool MatchesObjectIdentity(void* obj, const ObjectIdentity& expected) {
        if (!obj || !expected.IsValid()) return false;
        return GetObjectIdentity(obj).Matches(expected);
    }

    static void* SafeCallGetSpriteList(UIAtlasGetSpriteListFn fn, void* pAtlas) {
        __try {
            if (fn && pAtlas) {
                void* res = fn(pAtlas, nullptr);
                if (res) return res;
            }
            if (pAtlas) {
                void* listPtr = nullptr;
                if (SafeReadPtr((const void*)((uintptr_t)pAtlas + 0x28), &listPtr)) {
                    return listPtr;
                }
            }
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeGetSpriteListHeader(void* pAtlas, void*** pppElements, int32_t* pSize) {
        if (!pAtlas || !pppElements || !pSize) return false;
        void* pList = SafeCallGetSpriteList(pAtlasGetSpriteList, pAtlas);
        if (!pList) return false;
        void* pItemsArray = nullptr;
        int32_t size = 0;
        if (!SafeReadPtr((const void*)((uintptr_t)pList + 0x10), &pItemsArray)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pList + 0x18), &size)) return false;
        if (!pItemsArray || size <= 0 || size > 10000) return false;
        *pppElements = (void**)((uintptr_t)pItemsArray + 32);
        *pSize = size;
        return true;
    }

    static bool SafeReadSpriteItem(void* pSprite, Il2CppString** ppName, int32_t* pX, int32_t* pY, int32_t* pW, int32_t* pH,
                                   int32_t* pBL, int32_t* pBR, int32_t* pBT, int32_t* pBB,
                                   int32_t* pPL, int32_t* pPR, int32_t* pPT, int32_t* pPB) {
        if (!pSprite) return false;
        if (!SafeReadMemory((const void*)((uintptr_t)pSprite + s_off_spd_name), ppName)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_x), pX)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_y), pY)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_w), pW)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_h), pH)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_bl), pBL)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_br), pBR)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_bt), pBT)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_bb), pBB)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_pl), pPL)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_pr), pPR)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_pt), pPT)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)pSprite + s_off_spd_pb), pPB)) return false;
        return true;
    }

    static void SafeWriteSpriteItemRect(void* pSprite, int32_t x, int32_t y, int32_t w, int32_t h) {
        if (!pSprite) return;
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_x), x);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_y), y);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_w), w);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_h), h);
    }

    static void SafeWriteSpriteItemBorders(void* pSprite, int32_t bl, int32_t br, int32_t bt, int32_t bb) {
        if (!pSprite) return;
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_bl), bl);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_br), br);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_bt), bt);
        SafeWriteInt32((void*)((uintptr_t)pSprite + s_off_spd_bb), bb);
    }

    static void SafeCallMarkSpriteListChanged(MarkSpriteListAsChangedFn fn, void* atlas) {
        __try {
            if (fn && atlas) fn(atlas, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void ResolveUnityMethods() {
        if (!s_tex2dClass) {
            s_tex2dClass = Il2CppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D");
        }
        if (!s_byteClass) {
            s_byteClass = Il2CppUtils::GetClass("mscorlib.dll", "System", "Byte");
        }
        if (!pTexture2DCtor && s_tex2dClass) {
            pTexture2DCtor = (Texture2DCtorFn)Il2CppUtils::GetMethodAddr(s_tex2dClass, ".ctor", 2);
        }
        if (!pEncodeToPNG) {
            pEncodeToPNG = (EncodeToPNGFn)Il2CppUtils::GetMethodAddr("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion", "EncodeToPNG", 1);
        }
        if (!pLoadImage2) {
            pLoadImage2 = (LoadImage2Fn)Il2CppUtils::GetMethodAddr("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion", "LoadImage", 2);
            if (!pLoadImage2) {
                pLoadImage3 = (LoadImage3Fn)Il2CppUtils::GetMethodAddr("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion", "LoadImage", 3);
            }
        }
        if (!pIsReadable) {
            pIsReadable = (IsReadableFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "get_isReadable", 0);
            if (!pIsReadable) pIsReadable = (IsReadableFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", "get_isReadable", 0);
        }
        if (!pGetWidth) {
            pGetWidth = (TextureGetIntFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "get_width", 0);
        }
        if (!pGetHeight) {
            pGetHeight = (TextureGetIntFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "get_height", 0);
        }
        if (!pSetObjectName) {
            pSetObjectName = (SetObjectNameFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_name", 1);
        }
        if (!pSetHideFlags) {
            pSetHideFlags = (SetHideFlagsFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_hideFlags", 1);
        }
        if (!pDontDestroyOnLoad) {
            pDontDestroyOnLoad = (DontDestroyOnLoadFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "DontDestroyOnLoad", 1);
        }
        if (!pGetTemporaryRT) {
            pGetTemporaryRT = (GetTemporaryRTFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "RenderTexture", "GetTemporary", 3);
        }
        if (!pReleaseTemporaryRT) {
            pReleaseTemporaryRT = (ReleaseTemporaryRTFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "RenderTexture", "ReleaseTemporary", 1);
        }
        if (!pGetActiveRT) {
            pGetActiveRT = (GetActiveRTFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "RenderTexture", "get_active", 0);
        }
        if (!pSetActiveRT) {
            pSetActiveRT = (SetActiveRTFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "RenderTexture", "set_active", 1);
        }
        if (!pGraphicsBlit) {
            pGraphicsBlit = (GraphicsBlitFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Graphics", "Blit", 2);
        }
        if (!pDestroyObject) {
            pDestroyObject = (DestroyObjectFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "Destroy", 1);
        }
        if (!pReadPixels) {
            pReadPixels = (ReadPixelsFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", "ReadPixels", 3);
        }
        if (!pApplyTexture) {
            pApplyTexture = (ApplyTextureFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", "Apply", 2);
        }
        if (!pMarkSpriteListAsChanged) {
            pMarkSpriteListAsChanged = (MarkSpriteListAsChangedFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "MarkSpriteListAsChanged", 0);
        }
        if (!pAtlasGetSpriteList) {
            pAtlasGetSpriteList = (UIAtlasGetSpriteListFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_spriteList", 0);
        }
        if (!pAtlasMarkAsChanged) {
            pAtlasMarkAsChanged = (UIAtlasMarkAsChangedFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "MarkAsChanged", 0);
        }

        Il2CppClass* spDataKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "UISpriteData");
        if (spDataKlass && Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
            auto resolveField = [&](const char* fname, size_t& target) {
                FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(spDataKlass, fname);
                if (f) target = Il2Cpp::il2cpp_field_get_offset(f);
            };
            resolveField("name", s_off_spd_name);
            resolveField("x", s_off_spd_x);
            resolveField("y", s_off_spd_y);
            resolveField("width", s_off_spd_w);
            resolveField("height", s_off_spd_h);
            resolveField("borderLeft", s_off_spd_bl);
            resolveField("borderRight", s_off_spd_br);
            resolveField("borderTop", s_off_spd_bt);
            resolveField("borderBottom", s_off_spd_bb);
            resolveField("paddingLeft", s_off_spd_pl);
            resolveField("paddingRight", s_off_spd_pr);
            resolveField("paddingTop", s_off_spd_pt);
            resolveField("paddingBottom", s_off_spd_pb);
        }
    }

    static void WriteDumpItems(const std::vector<PendingDump>& items) {
        for (const auto& item : items) {
            std::error_code ec;
            std::filesystem::path p(item.path);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path(), ec);
            }
            std::ofstream file(item.path, std::ios::binary);
            if (file.is_open()) {
                file.write((const char*)item.data.data(), item.data.size());
                file.close();
            }
        }
    }

    static void BackgroundDumpWorker() {
        DumpWorkerState& state = GetDumpWorkerState();
        while (true) {
            std::vector<PendingDump> toWrite;
            bool shouldStop = false;
            {
                std::unique_lock<std::mutex> lock(state.mtx);
                state.wakeCv.wait_for(lock, std::chrono::milliseconds(500), [&state]() {
                    return state.stop || !state.queue.empty();
                });
                if (!state.queue.empty()) {
                    toWrite.swap(state.queue);
                }
                shouldStop = state.stop && state.queue.empty();
            }

            if (!toWrite.empty()) {
                WriteDumpItems(toWrite);
            }

            if (shouldStop) {
                std::lock_guard<std::mutex> lock(state.mtx);
                if (state.queue.empty()) {
                    state.exited = true;
                    state.started = false;
                    state.doneCv.notify_all();
                    return;
                }
            }
        }
    }

    static void QueueDumpFile(const std::string& path, std::vector<uint8_t>&& data) {
        DumpWorkerState& state = GetDumpWorkerState();
        {
            std::lock_guard<std::mutex> lock(state.mtx);
            state.queue.push_back({ path, std::move(data) });
        }
        state.wakeCv.notify_one();
    }

    bool Init() {
        Reload();

        DumpWorkerState& state = GetDumpWorkerState();
        std::lock_guard<std::mutex> lock(state.mtx);
        if (!state.started) {
            state.stop = false;
            state.exited = false;
            state.started = true;
            std::thread(BackgroundDumpWorker).detach();
        }
        return true;
    }

    void Shutdown(bool waitForWorker) {
        DumpWorkerState& state = GetDumpWorkerState();
        if (waitForWorker) {
            std::unique_lock<std::mutex> lock(state.mtx);
            if (state.started && !state.exited) {
                state.stop = true;
                state.wakeCv.notify_all();
                state.doneCv.wait_for(lock, std::chrono::milliseconds(2000), [&state]() {
                    return state.exited;
                });
            }
            if (!state.queue.empty()) {
                std::vector<PendingDump> remaining;
                remaining.swap(state.queue);
                lock.unlock();
                WriteDumpItems(remaining);
            }
        } else {
            // Process termination path: background threads may already be terminated by OS;
            // only flush synchronously if mutex is immediately acquirable.
            std::unique_lock<std::mutex> lock(state.mtx, std::try_to_lock);
            if (lock.owns_lock() && !state.queue.empty()) {
                std::vector<PendingDump> remaining;
                remaining.swap(state.queue);
                lock.unlock();
                WriteDumpItems(remaining);
            }
        }
    }

    // =========================================================================
    // Guard 1: Resolution & Canvas Dimension Match (Zero Cost)
    // =========================================================================
    static bool ReadPngDimensions(const std::string& path, int32_t& outW, int32_t& outH) {
        outW = 0;
        outH = 0;
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) return false;
        uint8_t header[24];
        file.read((char*)header, 24);
        if (file.gcount() < 24) return false;

        static const uint8_t pngSig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
        if (memcmp(header, pngSig, 8) != 0) return false;

        if (header[12] != 'I' || header[13] != 'H' || header[14] != 'D' || header[15] != 'R') return false;

        outW = ((int32_t)header[16] << 24) | ((int32_t)header[17] << 16) | ((int32_t)header[18] << 8) | (int32_t)header[19];
        outH = ((int32_t)header[20] << 24) | ((int32_t)header[21] << 16) | ((int32_t)header[22] << 8) | (int32_t)header[23];
        return (outW > 0 && outH > 0);
    }

    static std::mutex g_pngDimCacheMutex;
    static std::unordered_map<std::string, std::pair<int32_t, int32_t>> g_pngDimCache;

    static bool GetCachedPngDimensions(const std::string& path, int32_t& outW, int32_t& outH) {
        {
            std::lock_guard<std::mutex> lock(g_pngDimCacheMutex);
            auto it = g_pngDimCache.find(path);
            if (it != g_pngDimCache.end()) {
                outW = it->second.first;
                outH = it->second.second;
                return (outW > 0 && outH > 0);
            }
        }
        int32_t w = 0, h = 0;
        if (ReadPngDimensions(path, w, h)) {
            std::lock_guard<std::mutex> lock(g_pngDimCacheMutex);
            g_pngDimCache[path] = { w, h };
            outW = w;
            outH = h;
            return true;
        }
        return false;
    }

    static bool GetLiveTextureDimensions(void* pAsset, int32_t& outW, int32_t& outH) {
        outW = 0;
        outH = 0;
        if (!pAsset) return false;
        ResolveUnityMethods();
        if (pGetWidth && pGetHeight) {
            int32_t w = SafeCallGetInt(pGetWidth, pAsset);
            int32_t h = SafeCallGetInt(pGetHeight, pAsset);
            if (w > 0 && h > 0) {
                outW = w;
                outH = h;
                return true;
            }
        }
        return false;
    }

    static void* BlitAndEncodeToPNG(void* pTexture) {
        if (!pTexture || !pGetWidth || !pGetHeight || !pGetTemporaryRT || !pGraphicsBlit || !pGetActiveRT || !pSetActiveRT || !pReleaseTemporaryRT || !pEncodeToPNG) {
            return nullptr;
        }

        int32_t w = SafeCallGetInt(pGetWidth, pTexture);
        int32_t h = SafeCallGetInt(pGetHeight, pTexture);
        if (w <= 0 || h <= 0) return nullptr;

        void* rt = SafeCallGetTempRT(pGetTemporaryRT, w, h);
        if (!rt) return nullptr;

        SafeCallBlit(pGraphicsBlit, pTexture, rt);

        void* prevActive = SafeCallGetActiveRT(pGetActiveRT);
        SafeCallSetActiveRT(pSetActiveRT, rt);

        Il2CppObject* readableTex = Il2Cpp::il2cpp_object_new(s_tex2dClass);
        if (readableTex && pTexture2DCtor) {
            SafeCallTexCtor(pTexture2DCtor, readableTex, w, h);
        }

        if (readableTex && pReadPixels) {
            SafeCallReadPixels(pReadPixels, readableTex, (float)w, (float)h);
            if (pApplyTexture) {
                SafeCallApply(pApplyTexture, readableTex);
            }
        }

        SafeCallSetActiveRT(pSetActiveRT, prevActive);
        SafeCallReleaseTempRT(pReleaseTemporaryRT, rt);

        void* pngArray = nullptr;
        if (readableTex) {
            pngArray = SafeCallEncodeToPNG(pEncodeToPNG, readableTex);
            if (pDestroyObject) {
                SafeCallDestroy(pDestroyObject, readableTex);
            }
        }
        return pngArray;
    }

    static uint32_t ComputeLiveTextureCRC(void* pTexture, bool allowGpuBlit = false) {
        if (!pTexture || IsReplacementTexture(pTexture)) return 0;
        ResolveUnityMethods();
        if (!pEncodeToPNG) return 0;

        bool readable = pIsReadable ? SafeCallIsReadable(pIsReadable, pTexture) : false;
        void* pngArray = nullptr;

        if (readable) {
            pngArray = SafeCallEncodeToPNG(pEncodeToPNG, pTexture);
        }
        if (!pngArray && allowGpuBlit) {
            pngArray = BlitAndEncodeToPNG(pTexture);
        }
        if (pngArray) {
            uintptr_t len = 0;
            if (SafeReadMemory((const void*)((uintptr_t)pngArray + 24), &len) && len > 0 && len <= (128u << 20)) {
                uint8_t* pData = (uint8_t*)pngArray + 32;
                uint8_t firstByte = 0, lastByte = 0;
                if (SafeReadMemory(pData, &firstByte) && SafeReadMemory(pData + len - 1, &lastByte)) {
                    return ComputeCRC32(pData, len);
                }
            }
        }
        return 0;
    }

    static uint32_t ComputeLiveAtlasCRC(void* pAtlas) {
        if (!pAtlas) return 0;
        ResolveUnityMethods();
        void** pElements = nullptr;
        int32_t size = 0;
        if (!SafeGetSpriteListHeader(pAtlas, &pElements, &size) || !pElements || size <= 0) {
            return 0;
        }

        std::string spriteDump;
        for (int32_t i = 0; i < size; ++i) {
            void* pSprite = nullptr;
            if (!SafeReadPtr(&pElements[i], &pSprite) || !pSprite) continue;

            Il2CppString* sName = nullptr;
            int32_t curX = 0, curY = 0, curW = 0, curH = 0, bl = 0, br = 0, bt = 0, bb = 0;
            int32_t pl = 0, pr = 0, pt = 0, pb = 0;
            if (!SafeReadSpriteItem(pSprite, &sName, &curX, &curY, &curW, &curH, &bl, &br, &bt, &bb, &pl, &pr, &pt, &pb)) continue;

            std::string spName = sName ? Il2CppUtils::Il2CppStringToUtf8(sName) : "";
            if (!spName.empty()) {
                spriteDump += spName + ":" + std::to_string(curX) + "," + std::to_string(curY) + ";";
            }
        }
        if (spriteDump.empty()) return 0;
        return ComputeCRC32((const uint8_t*)spriteDump.data(), spriteDump.size());
    }

    static bool CheckGuard1(void* pAsset, const std::string& replacementPath, const std::string& assetName) {
        if (!pAsset || replacementPath.empty() || IsReplacementTexture(pAsset)) return true;
        std::string rejectKey = "G1:" + assetName + "|" + replacementPath;
        {
            std::lock_guard<std::mutex> lock(g_rejectedReplacementsMutex);
            if (g_rejectedReplacements.find(rejectKey) != g_rejectedReplacements.end()) {
                return false;
            }
        }
        int32_t liveW = 0, liveH = 0;
        if (!GetLiveTextureDimensions(pAsset, liveW, liveH) || liveW <= 0 || liveH <= 0) {
            return true; // Not a texture or dimensions not accessible, allow
        }
        int32_t repW = 0, repH = 0;
        if (!GetCachedPngDimensions(replacementPath, repW, repH) || repW <= 0 || repH <= 0) {
            return true; // Not a valid PNG or header unreadable, allow
        }
        if (repW != liveW || repH != liveH) {
            {
                std::lock_guard<std::mutex> lock(g_rejectedReplacementsMutex);
                g_rejectedReplacements.insert(rejectKey);
            }
            char buf[512];
            snprintf(buf, sizeof(buf), "[Texture] Guard 1 Triggered: Rejecting replacement '%s' for '%s'. Live dimensions (%dx%d) != Replacement dimensions (%dx%d).",
                replacementPath.c_str(), assetName.c_str(), liveW, liveH, repW, repH);
            Logger::Log(buf);
            return false;
        }
        return true;
    }

    // =========================================================================
    // Guard 2: Bundle Manifest Hash / Asset CRC Stamp (.bundle_meta.json)
    // =========================================================================
    struct BundleMetaInfo {
        bool loaded = false;
        bool exists = false;
        std::string bundleName;
        std::string bundleStem;
        uint32_t crc = 0;
        std::string manifestHash;
    };
    static std::mutex g_bundleMetaMutex;
    static std::unordered_map<std::string, BundleMetaInfo> g_bundleMetaCache;

    static BundleMetaInfo GetBundleMetaForPath(const std::string& filePath) {
        std::filesystem::path p(filePath);
        std::string dir = p.parent_path().string();
        {
            std::lock_guard<std::mutex> lock(g_bundleMetaMutex);
            auto it = g_bundleMetaCache.find(dir);
            if (it != g_bundleMetaCache.end()) {
                return it->second;
            }
        }

        BundleMetaInfo meta;
        meta.loaded = true;
        std::string metaFile = dir + "/.bundle_meta.json";
        DWORD attr = GetFileAttributesA(metaFile.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            std::string content;
            std::string err;
            JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(metaFile, content, &err, '{');
            if (st == JsonUtils::LoadStatus::Ok) {
                meta.exists = true;
                if (!JsonUtils::ExtractUInt32Field(content, "crc", meta.crc, 0)) {
                    JsonUtils::ExtractUInt32Field(content, "crc_hex", meta.crc, 16);
                }
                meta.bundleName = JsonUtils::ExtractStringField(content, "bundle_name");
                meta.bundleStem = JsonUtils::ExtractStringField(content, "bundle_stem");
                meta.manifestHash = JsonUtils::ExtractStringField(content, "manifest_hash");
            } else {
                meta.exists = false;
                if (st == JsonUtils::LoadStatus::Invalid) {
                    Log("[JsonLinter] Rejected malformed JSON '%s': %s\n", metaFile.c_str(), err.c_str());
                }
            }
        } else {
            meta.exists = false;
        }

        {
            std::lock_guard<std::mutex> lock(g_bundleMetaMutex);
            g_bundleMetaCache[dir] = meta;
        }
        return meta;
    }

    static bool CheckGuard2(void* pAsset, const std::string& replacementPath, const std::string& assetName) {
        if (!pAsset || replacementPath.empty() || IsReplacementTexture(pAsset)) return true;

        BundleMetaInfo meta = GetBundleMetaForPath(replacementPath);
        if (!meta.exists || meta.crc == 0) {
            return true; // No .bundle_meta.json or unconstrained CRC, allow replacement
        }

        std::string rejectKey = "G2:" + assetName + "|" + replacementPath;
        {
            std::lock_guard<std::mutex> lock(g_rejectedReplacementsMutex);
            if (g_rejectedReplacements.find(rejectKey) != g_rejectedReplacements.end()) {
                return false;
            }
        }

        uint32_t liveCrc = 0;
        std::string rawBundle;
        bool isCustom = false;
        std::string stem = DeduceAssetBundleInfo(pAsset, assetName, &rawBundle, &liveCrc, &isCustom);
        if (isCustom) {
            return true;
        }

        uint32_t manifestCrc = 0;
        std::string mHash;
        if (!meta.bundleName.empty()) {
            mHash = QueryManifestHash(meta.bundleName);
            if (!mHash.empty()) {
                manifestCrc = ManifestHashToCRC(mHash);
            }
        }
        if (manifestCrc == 0 && !rawBundle.empty()) {
            mHash = QueryManifestHash(rawBundle);
            if (!mHash.empty()) {
                manifestCrc = ManifestHashToCRC(mHash);
            }
        }
        if (manifestCrc == 0 && !assetName.empty()) {
            mHash = QueryManifestHash(assetName);
            if (!mHash.empty()) {
                manifestCrc = ManifestHashToCRC(mHash);
            }
        }

        // If liveCrc is still 0, compute it directly from the live Unity asset in memory!
        if (liveCrc == 0 && pAsset) {
            if (IsAtlas(assetName, pAsset)) {
                liveCrc = ComputeLiveAtlasCRC(pAsset);
            } else {
                liveCrc = ComputeLiveTextureCRC(pAsset, true /* allowGpuBlit = true */);
            }
            if (liveCrc != 0) {
                ObjectIdentity assetId = GetObjectIdentity(pAsset);
                UpdateCachedBundleCrc(pAsset, assetId, liveCrc, mHash);
            }
        }

        // Validate: Does meta match live asset or manifest?
        bool matched = false;
        if (liveCrc != 0 && meta.crc == liveCrc) {
            matched = true;
        } else if (manifestCrc != 0 && meta.crc == manifestCrc) {
            matched = true;
        } else if (!meta.manifestHash.empty() && !mHash.empty() && meta.manifestHash == mHash) {
            matched = true;
        }

        if (!matched && (liveCrc != 0 || manifestCrc != 0 || !mHash.empty() || meta.crc != 0)) {
            {
                std::lock_guard<std::mutex> lock(g_rejectedReplacementsMutex);
                g_rejectedReplacements.insert(rejectKey);
            }
            char buf[512];
            snprintf(buf, sizeof(buf),
                "[Texture] Guard 2 Triggered: CRC mismatch for '%s' ('%s'). Live CRC: 0x%08X, Manifest CRC: 0x%08X (Hash: %s) != Meta CRC: 0x%08X. Rejecting replacement.",
                assetName.c_str(), replacementPath.c_str(), liveCrc, manifestCrc, mHash.c_str(), meta.crc);
            Logger::Log(buf);
            return false;
        }

        return true;
    }

    static void EnsureBundleMetaFile(const std::string& outDir, const std::string& bundleStem, const std::string& rawBundleName, uint32_t crc, const std::string& manifestHash = "") {
        std::string metaPath = outDir + "/.bundle_meta.json";
        DWORD attr = GetFileAttributesA(metaPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            if (crc == 0) return;
            BundleMetaInfo existing = GetBundleMetaForPath(metaPath);
            if (existing.crc != 0) return;
        }

        std::error_code ec;
        std::filesystem::create_directories(outDir, ec);

        char hexBuf[32];
        snprintf(hexBuf, sizeof(hexBuf), "0x%08X", crc);

        std::ofstream f(metaPath);
        if (f.is_open()) {
            f << "{\n";
            f << "  \"bundle_name\": \"" << rawBundleName << "\",\n";
            f << "  \"bundle_stem\": \"" << bundleStem << "\",\n";
            f << "  \"crc\": " << crc << ",\n";
            f << "  \"crc_hex\": \"" << hexBuf << "\"";
            if (!manifestHash.empty()) {
                f << ",\n  \"manifest_hash\": \"" << manifestHash << "\"";
            }
            f << "\n}\n";
            f.close();
            {
                std::lock_guard<std::mutex> lock(g_bundleMetaMutex);
                g_bundleMetaCache.erase(outDir);
            }
            Logger::Log(("[Texture] Generated .bundle_meta.json in " + outDir).c_str());
        }
    }

    // =========================================================================
    // Strategy 4: Directory Scanning & Scoped Resolution
    // =========================================================================
    static void ScanDirectoryRecursive(const std::string& dir,
                                       std::unordered_map<std::string, std::string>& pngMap,
                                       std::unordered_map<std::string, std::string>* pJsonMap) {
        std::string search = dir + "/*";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(search.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            std::string fullPath = dir + "/" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ScanDirectoryRecursive(fullPath, pngMap, pJsonMap);
            } else {
                std::string fname = fd.cFileName;
                size_t dot = fname.rfind('.');
                if (dot != std::string::npos) {
                    std::string ext = fname.substr(dot);
                    for (char& c : ext) c = (char)tolower((unsigned char)c);
                    std::string baseName = fname.substr(0, dot);
                    if (ext == ".png") {
                        pngMap[baseName] = fullPath;
                    } else if (ext == ".json" && pJsonMap) {
                        (*pJsonMap)[baseName] = fullPath;
                    }
                }
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    static void ScanScopedDirectory(const std::string& rootDir,
                                    std::unordered_map<std::string, std::unordered_map<std::string, std::string>>& scopedPngs,
                                    std::unordered_map<std::string, std::unordered_map<std::string, std::string>>* pScopedJsons,
                                    std::unordered_map<std::string, std::string>& globalPngs,
                                    std::unordered_map<std::string, std::string>* pGlobalJsons) {
        std::string search = rootDir + "/*";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(search.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            std::string childName = fd.cFileName;
            std::string childPath = rootDir + "/" + childName;

            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::string stem = ExtractBundleStem(childName);
                std::unordered_map<std::string, std::string> subPngs;
                std::unordered_map<std::string, std::string> subJsons;
                ScanDirectoryRecursive(childPath, subPngs, pScopedJsons ? &subJsons : nullptr);

                for (const auto& kv : subPngs) {
                    scopedPngs[stem][kv.first] = kv.second;
                    std::string lowerChild = childName;
                    for (char& c : lowerChild) c = (char)tolower((unsigned char)c);
                    if (lowerChild != stem) {
                        scopedPngs[lowerChild][kv.first] = kv.second;
                    }
                }
                if (pScopedJsons) {
                    for (const auto& kv : subJsons) {
                        (*pScopedJsons)[stem][kv.first] = kv.second;
                        std::string lowerChild = childName;
                        for (char& c : lowerChild) c = (char)tolower((unsigned char)c);
                        if (lowerChild != stem) {
                            (*pScopedJsons)[lowerChild][kv.first] = kv.second;
                        }
                    }
                }
            } else {
                size_t dot = childName.rfind('.');
                if (dot != std::string::npos) {
                    std::string ext = childName.substr(dot);
                    for (char& c : ext) c = (char)tolower((unsigned char)c);
                    std::string baseName = childName.substr(0, dot);
                    if (ext == ".png") {
                        globalPngs[baseName] = childPath;
                    } else if (ext == ".json" && pGlobalJsons) {
                        (*pGlobalJsons)[baseName] = childPath;
                    }
                }
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    void Reload() {
        std::unique_lock<std::shared_mutex> lock(g_textureMutex);
        FreeTextureGCHandlesLocked();
        {
            std::lock_guard<std::mutex> rejectLock(g_rejectedReplacementsMutex);
            g_rejectedReplacements.clear();
        }
        {
            std::lock_guard<std::mutex> dimLock(g_pngDimCacheMutex);
            g_pngDimCache.clear();
        }
        {
            std::lock_guard<std::mutex> metaLock(g_bundleMetaMutex);
            g_bundleMetaCache.clear();
        }
        g_scopedAtlasReplacementPngs.clear();
        g_scopedAtlasReplacementJsons.clear();
        g_scopedTexture2dReplacementPngs.clear();
        g_atlasReplacementPngs.clear();
        g_atlasReplacementJsons.clear();
        g_texture2dReplacementPngs.clear();
        g_legacyReplacementPngs.clear();
        g_legacyReplacementJsons.clear();

        std::string modDir = Config::GetModDirectory();
        std::string transDir = ResolveSubdir(modDir, "translations", { "translations", "Translations" });
        DWORD transAttr = GetFileAttributesA(transDir.c_str());
        if (transAttr == INVALID_FILE_ATTRIBUTES || !(transAttr & FILE_ATTRIBUTE_DIRECTORY)) {
            transDir = modDir;
        }
        std::string texDir = ResolveSubdir(transDir, "textures", { "textures", "Textures" });

        // 1. Scan translations/textures/Atlas/ (Scoped + Global fallback)
        std::string atlasDir = ResolveSubdir(texDir, "Atlas", { "Atlas", "atlas" });
        ScanScopedDirectory(atlasDir, g_scopedAtlasReplacementPngs, &g_scopedAtlasReplacementJsons,
                            g_atlasReplacementPngs, &g_atlasReplacementJsons);

        // 2. Scan translations/textures/Texture2D/ (Scoped + Global fallback)
        std::string tex2dDir = ResolveSubdir(texDir, "Texture2D", { "Texture2D", "texture2d", "Texture2d", "textures2d" });
        ScanScopedDirectory(tex2dDir, g_scopedTexture2dReplacementPngs, nullptr,
                            g_texture2dReplacementPngs, nullptr);

        // 3. Scan translations/textures/ root (legacy fallback)
        ScanDirectoryRecursive(texDir, g_legacyReplacementPngs, &g_legacyReplacementJsons);

        size_t scopedAtlasCount = 0;
        for (const auto& kv : g_scopedAtlasReplacementPngs) scopedAtlasCount += kv.second.size();
        size_t scopedTex2dCount = 0;
        for (const auto& kv : g_scopedTexture2dReplacementPngs) scopedTex2dCount += kv.second.size();

        char buf[384];
        snprintf(buf, sizeof(buf), "[Texture] Scanned replacements: Atlas (Scoped: %zu in %zu bundles, Global: %zu, JSON: %zu), Texture2D (Scoped: %zu in %zu bundles, Global: %zu), Legacy: %zu",
            scopedAtlasCount, g_scopedAtlasReplacementPngs.size(), g_atlasReplacementPngs.size(), g_atlasReplacementJsons.size(),
            scopedTex2dCount, g_scopedTexture2dReplacementPngs.size(), g_texture2dReplacementPngs.size(),
            g_legacyReplacementPngs.size() + g_legacyReplacementJsons.size());
        Logger::Log(buf);

        TextureHook::ClearCache();
    }

    static std::string FindReplacementPath(const std::string& name, bool isAtlas, void* pAsset) {
        if (name.empty()) return "";

        std::string stem;
        if (pAsset || !name.empty()) {
            stem = DeduceAssetBundleInfo(pAsset, name, nullptr, nullptr);
        }

        std::string shortStem;
        if (!stem.empty()) {
            size_t under = stem.find('_');
            if (under != std::string::npos && under + 1 < stem.size()) {
                shortStem = stem.substr(under + 1);
            }
        }

        std::unordered_set<std::string> rejectedPaths;
        auto tryCheck = [&](const std::string& path) -> bool {
            if (path.empty()) return false;
            if (rejectedPaths.find(path) != rejectedPaths.end()) return false;
            if (!CheckGuard1(pAsset, path, name) || !CheckGuard2(pAsset, path, name)) {
                rejectedPaths.insert(path);
                return false;
            }
            return true;
        };

        std::shared_lock<std::shared_mutex> lock(g_textureMutex);

        if (isAtlas) {
            if (!stem.empty()) {
                auto itStem = g_scopedAtlasReplacementPngs.find(stem);
                if (itStem != g_scopedAtlasReplacementPngs.end()) {
                    auto itFile = itStem->second.find(name);
                    if (itFile != itStem->second.end() && tryCheck(itFile->second)) {
                        return itFile->second;
                    }
                }
                if (!shortStem.empty()) {
                    auto itShort = g_scopedAtlasReplacementPngs.find(shortStem);
                    if (itShort != g_scopedAtlasReplacementPngs.end()) {
                        auto itFile = itShort->second.find(name);
                        if (itFile != itShort->second.end() && tryCheck(itFile->second)) {
                            return itFile->second;
                        }
                    }
                }
            }
            auto itGlobal = g_atlasReplacementPngs.find(name);
            if (itGlobal != g_atlasReplacementPngs.end() && tryCheck(itGlobal->second)) {
                return itGlobal->second;
            }
            auto itLegacy = g_legacyReplacementPngs.find(name);
            if (itLegacy != g_legacyReplacementPngs.end() && tryCheck(itLegacy->second)) {
                return itLegacy->second;
            }
        } else {
            // Split-alpha UI banners (tx_uTex_dear_level_up_*_C) combine RGB with a separate *_A mask.
            // Replacing *_C without a matching *_A clips English text through the original Japanese strokes.
            if (name.rfind("tx_uTex_dear_level_up_", 0) == 0 &&
                name.size() > 2 && name.compare(name.size() - 2, 2, "_C") == 0) {
                std::string alphaName = name.substr(0, name.size() - 2) + "_A";
                bool hasAlpha = (g_texture2dReplacementPngs.find(alphaName) != g_texture2dReplacementPngs.end()) ||
                                (g_legacyReplacementPngs.find(alphaName) != g_legacyReplacementPngs.end());
                if (!hasAlpha && !stem.empty()) {
                    auto itStem = g_scopedTexture2dReplacementPngs.find(stem);
                    if (itStem != g_scopedTexture2dReplacementPngs.end() && itStem->second.find(alphaName) != itStem->second.end()) {
                        hasAlpha = true;
                    }
                    if (!hasAlpha && !shortStem.empty()) {
                        auto itShort = g_scopedTexture2dReplacementPngs.find(shortStem);
                        if (itShort != g_scopedTexture2dReplacementPngs.end() && itShort->second.find(alphaName) != itShort->second.end()) {
                            hasAlpha = true;
                        }
                    }
                }
                if (!hasAlpha) {
                    return "";
                }
            }
            if (!stem.empty()) {
                auto itStem = g_scopedTexture2dReplacementPngs.find(stem);
                if (itStem != g_scopedTexture2dReplacementPngs.end()) {
                    auto itFile = itStem->second.find(name);
                    if (itFile != itStem->second.end() && tryCheck(itFile->second)) {
                        return itFile->second;
                    }
                }
                if (!shortStem.empty()) {
                    auto itShort = g_scopedTexture2dReplacementPngs.find(shortStem);
                    if (itShort != g_scopedTexture2dReplacementPngs.end()) {
                        auto itFile = itShort->second.find(name);
                        if (itFile != itShort->second.end() && tryCheck(itFile->second)) {
                            return itFile->second;
                        }
                    }
                }
            }
            auto itGlobal = g_texture2dReplacementPngs.find(name);
            if (itGlobal != g_texture2dReplacementPngs.end() && tryCheck(itGlobal->second)) {
                return itGlobal->second;
            }
            auto itLegacy = g_legacyReplacementPngs.find(name);
            if (itLegacy != g_legacyReplacementPngs.end() && tryCheck(itLegacy->second)) {
                return itLegacy->second;
            }
        }

        return "";
    }

    static std::string FindReplacementJsonPath(const std::string& name, void* pAtlas) {
        if (name.empty()) return "";

        std::string stem;
        if (pAtlas || !name.empty()) {
            stem = DeduceAssetBundleInfo(pAtlas, name, nullptr, nullptr);
        }
        std::string shortStem;
        if (!stem.empty()) {
            size_t under = stem.find('_');
            if (under != std::string::npos && under + 1 < stem.size()) {
                shortStem = stem.substr(under + 1);
            }
        }

        std::unordered_set<std::string> rejectedPaths;
        auto tryCheck = [&](const std::string& path) -> bool {
            if (path.empty()) return false;
            if (rejectedPaths.find(path) != rejectedPaths.end()) return false;
            if (!CheckGuard2(pAtlas, path, name)) {
                rejectedPaths.insert(path);
                return false;
            }
            return true;
        };

        std::shared_lock<std::shared_mutex> lock(g_textureMutex);

        if (!stem.empty()) {
            auto itStem = g_scopedAtlasReplacementJsons.find(stem);
            if (itStem != g_scopedAtlasReplacementJsons.end()) {
                auto itFile = itStem->second.find(name);
                if (itFile != itStem->second.end() && tryCheck(itFile->second)) {
                    return itFile->second;
                }
            }
            if (!shortStem.empty()) {
                auto itShort = g_scopedAtlasReplacementJsons.find(shortStem);
                if (itShort != g_scopedAtlasReplacementJsons.end()) {
                    auto itFile = itShort->second.find(name);
                    if (itFile != itShort->second.end() && tryCheck(itFile->second)) {
                        return itFile->second;
                    }
                }
            }
        }

        auto itGlobal = g_atlasReplacementJsons.find(name);
        if (itGlobal != g_atlasReplacementJsons.end() && tryCheck(itGlobal->second)) {
            return itGlobal->second;
        }

        auto itLegacy = g_legacyReplacementJsons.find(name);
        if (itLegacy != g_legacyReplacementJsons.end() && tryCheck(itLegacy->second)) {
            return itLegacy->second;
        }

        return "";
    }

    bool HasReplacement(const std::string& name, bool isAtlas, void* pAsset) {
        if (name.empty()) return false;

        if (!FindReplacementPath(name, isAtlas, pAsset).empty()) return true;
        if (isAtlas && !FindReplacementJsonPath(name, pAsset).empty()) return true;

        static std::atomic<int> s_retryCount{0};
        if (s_retryCount.fetch_add(1) < 3) {
            bool empty = false;
            {
                std::shared_lock<std::shared_mutex> lock(g_textureMutex);
                empty = g_atlasReplacementPngs.empty() && g_texture2dReplacementPngs.empty() &&
                        g_scopedAtlasReplacementPngs.empty() && g_scopedTexture2dReplacementPngs.empty();
            }
            if (empty) {
                Logger::Log("[Texture] Replacements empty, attempting reload (permission might be newly granted)...");
                Reload();
                if (!FindReplacementPath(name, isAtlas, pAsset).empty()) return true;
                if (isAtlas && !FindReplacementJsonPath(name, pAsset).empty()) return true;
            }
        }

        return false;
    }

    static void* CreateTextureFromPngFile(const std::string& name, const std::string& filePath) {
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open()) {
            char errBuf[512];
            snprintf(errBuf, sizeof(errBuf), "[Texture] Failed to open '%s' (errno: %d). If on Android 13+, check 'Photos & Videos' or 'All Files Access' permission.", filePath.c_str(), errno);
            Logger::Log(errBuf);
            return nullptr;
        }

        file.seekg(0, std::ios::end);
        size_t size = (size_t)file.tellg();
        file.seekg(0, std::ios::beg);
        if (size == 0) return nullptr;

        std::vector<uint8_t> rawBytes(size);
        file.read((char*)rawBytes.data(), size);
        file.close();

        ResolveUnityMethods();
        if (!s_tex2dClass || !s_byteClass || !Il2Cpp::il2cpp_object_new || !Il2Cpp::il2cpp_array_new) {
            return nullptr;
        }

        Il2CppObject* texObj = Il2Cpp::il2cpp_object_new(s_tex2dClass);
        if (!texObj) return nullptr;

        if (pTexture2DCtor) {
            SafeCallTexCtor(pTexture2DCtor, texObj, 2, 2);
        }

        Il2CppArray* byteArray = (Il2CppArray*)Il2Cpp::il2cpp_array_new(s_byteClass, rawBytes.size());
        if (!byteArray) return nullptr;

        uint8_t* pDst = (uint8_t*)byteArray + 32;
        memcpy(pDst, rawBytes.data(), rawBytes.size());

        bool loadSuccess = false;
        if (pLoadImage2) {
            loadSuccess = SafeCallLoadImage2(pLoadImage2, texObj, byteArray);
        } else if (pLoadImage3) {
            loadSuccess = SafeCallLoadImage3(pLoadImage3, texObj, byteArray);
        }

        if (!loadSuccess) {
            char errBuf[256];
            snprintf(errBuf, sizeof(errBuf), "[Texture] Failed to LoadImage for '%s' (%zu bytes).", name.c_str(), size);
            Logger::Log(errBuf);
            return nullptr;
        }

        if (pSetObjectName) {
            Il2CppString* sName = Il2CppUtils::Utf8ToIl2CppString(name);
            if (sName) {
                SafeCallSetObjectName(pSetObjectName, texObj, sName);
            }
        }

        // Prevent Unity's asset cleanup (Resources.UnloadUnusedAssets) and scene transitions
        // from destroying our custom texture.
        // HideFlags.HideAndDontSave = 61 = DontUnloadUnusedAsset (32) | DontSaveInBuild (16) | NotEditable (8) | DontSaveInEditor (4) | HideInHierarchy (1)
        if (pSetHideFlags) {
            SafeCallSetHideFlags(pSetHideFlags, texObj, 61);
        }
        if (pDontDestroyOnLoad) {
            SafeCallDontDestroyOnLoad(pDontDestroyOnLoad, texObj);
        }

        RegisterReplacementTexture(texObj);
        RegisterAssetOrigin(texObj, name, 0, true);

        char okBuf[256];
        snprintf(okBuf, sizeof(okBuf), "[Texture] Successfully loaded custom Texture2D '%s' (%zu bytes) from disk!", name.c_str(), size);
        Logger::Log(okBuf);
        return texObj;
    }

    void* GetReplacementTexture(const std::string& name, bool isAtlas, void* pAsset) {
        if (name.empty()) return nullptr;

        std::string filePath = FindReplacementPath(name, isAtlas, pAsset);
        if (filePath.empty()) return nullptr;

        {
            std::shared_lock<std::shared_mutex> lock(g_textureMutex);
            auto itCached = g_cachedTexturesByPath.find(filePath);
            if (itCached != g_cachedTexturesByPath.end()) {
                if (IsObjectAlive(itCached->second)) {
                    RegisterReplacementTexture(itCached->second);
                    return itCached->second;
                }
            }
        }

        void* newTex = CreateTextureFromPngFile(name, filePath);
        if (!newTex) return nullptr;

        {
            std::unique_lock<std::shared_mutex> lock(g_textureMutex);
            auto itCached = g_cachedTexturesByPath.find(filePath);
            if (itCached != g_cachedTexturesByPath.end() && IsObjectAlive(itCached->second)) {
                RegisterReplacementTexture(itCached->second);
                return itCached->second;
            }
            if (Il2Cpp::il2cpp_gchandle_new) {
                uintptr_t gcHandle = Il2Cpp::il2cpp_gchandle_new((Il2CppObject*)newTex, true);
                if (gcHandle != 0) {
                    g_textureGCHandles.push_back(gcHandle);
                }
            }
            g_cachedTexturesByPath[filePath] = newTex;
            RegisterReplacementTexture(newTex);
        }
        return newTex;
    }

    static std::string GetTextureCategory(const std::string& name) {
        std::string lower = name;
        for (char& c : lower) c = (char)tolower((unsigned char)c);

        if (lower.find("banner") != std::string::npos) return "banner";
        if (lower.rfind("comic", 0) == 0) return "comic";
        if (lower.find("logo") != std::string::npos) return "logo";
        if (lower.rfind("icon", 0) == 0) return "icon";
        if (lower.rfind("still", 0) == 0 || lower.find("_still_") != std::string::npos) return "still";
        if (lower.rfind("gacha", 0) == 0) return "gacha";
        if (lower.rfind("item", 0) == 0) return "item";
        if (lower.rfind("unit", 0) == 0) return "unit";
        if (lower.rfind("equip", 0) == 0) return "equip";
        if (lower.rfind("stamp", 0) == 0) return "stamp";
        if (lower.rfind("fx", 0) == 0) return "fx";
        if (lower.rfind("font", 0) == 0) return "font";

        size_t firstUnderscore = lower.find('_');
        if (firstUnderscore != std::string::npos && firstUnderscore >= 3) {
            std::string token = lower.substr(0, firstUnderscore);
            bool allAlpha = true;
            for (char c : token) {
                if (!isalpha((unsigned char)c)) { allAlpha = false; break; }
            }
            if (allAlpha) {
                return token;
            }
        }

        return "misc";
    }

    static bool IsEphemeralRuntimeTexture(const std::string& name) {
        if (name.empty()) return true;
        std::string lower = name;
        for (char& c : lower) c = (char)tolower((unsigned char)c);
        return lower == "mixtexture" ||
               lower == "font texture" ||
               lower == "combined mesh" ||
               lower == "unitywhite" ||
               lower == "unityblack" ||
               lower == "unitygrey" ||
               lower == "unitynormal" ||
               lower == "unitydefaultresource" ||
               lower == "default-particle" ||
               lower == "default-line" ||
               lower == "spritedefault";
    }

    void DumpTexture(void* pTexture, const std::string& name, bool isAtlas) {
        if (!pTexture || name.empty() || IsReplacementTexture(pTexture)) return;

        if (!isAtlas && IsEphemeralRuntimeTexture(name)) {
            return; // Guard: never dump runtime-composited / engine scratch textures (e.g. MixTexture)
        }

        if (!isAtlas && IsAtlas(name, pTexture)) {
            return; // Guard: never dump an Atlas into Texture2D
        }

        if (HasReplacement(name, isAtlas, pTexture)) {
            return; // Already has a translation replacement
        }

        std::string rawBundle;
        uint32_t liveCrc = 0;
        bool isCustom = false;
        std::string bundleStem = DeduceAssetBundleInfo(pTexture, name, &rawBundle, &liveCrc, &isCustom);

        if (isCustom || IsReplacementTexture(pTexture)) {
            return; // Guard: NEVER dump translation / mod assets!
        }

        std::string effectiveStem = !bundleStem.empty() ? bundleStem : (isAtlas ? ExtractBundleStem(name) : GetTextureCategory(name));
        if (effectiveStem.empty()) effectiveStem = "misc";

        std::string outDir;
        if (isAtlas) {
            outDir = !bundleStem.empty() ? (GetDumpedTextureAtlasDir() + "/" + bundleStem) : (GetDumpedTextureAtlasDir() + "/" + effectiveStem);
        } else {
            outDir = GetDumpedTexture2DDir() + "/" + effectiveStem;
        }
        std::string targetPath = outDir + "/" + name + ".png";

        DWORD attr = GetFileAttributesA(targetPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            if (isAtlas) g_dumpedAtlasTextures.insert(targetPath);
            else g_dumpedTexture2DTextures.insert(targetPath);
            return; // Already dumped to disk
        }

        {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            auto& setRef = isAtlas ? g_dumpedAtlasTextures : g_dumpedTexture2DTextures;
            if (setRef.find(targetPath) != setRef.end()) {
                return;
            }
            setRef.insert(targetPath);
        }

        ResolveUnityMethods();
        if (!pEncodeToPNG) return;

        bool readable = pIsReadable ? SafeCallIsReadable(pIsReadable, pTexture) : false;
        void* pngArray = nullptr;

        if (readable) {
            pngArray = SafeCallEncodeToPNG(pEncodeToPNG, pTexture);
        }

        if (!pngArray) {
            pngArray = BlitAndEncodeToPNG(pTexture);
        }

        if (pngArray) {
            uintptr_t len = 0;
            if (SafeReadMemory((const void*)((uintptr_t)pngArray + 24), &len) && len > 0 && len <= (128u << 20)) {
                uint8_t* pData = (uint8_t*)pngArray + 32;
                uint8_t firstByte = 0, lastByte = 0;
                if (SafeReadMemory(pData, &firstByte) && SafeReadMemory(pData + len - 1, &lastByte)) {
                    std::vector<uint8_t> bytes(pData, pData + len);
                    std::string mHash;
                    if (!rawBundle.empty()) mHash = QueryManifestHash(rawBundle);
                    if (mHash.empty() && !name.empty()) mHash = QueryManifestHash(name);
                    if (liveCrc == 0 && !mHash.empty()) {
                        liveCrc = ManifestHashToCRC(mHash);
                    }
                    if (liveCrc == 0) {
                        liveCrc = ComputeCRC32(pData, len);
                    }
                    if (pTexture) {
                        ObjectIdentity texId = GetObjectIdentity(pTexture);
                        UpdateCachedBundleCrc(pTexture, texId, liveCrc, mHash);
                    }
                    std::string bundleNameForMeta = !rawBundle.empty() ? rawBundle : name;
                    EnsureBundleMetaFile(outDir, effectiveStem, bundleNameForMeta, liveCrc, mHash);
                    QueueDumpFile(targetPath, std::move(bytes));

                    char buf[256];
                    snprintf(buf, sizeof(buf), "[Texture] Dumped %s '%s' (%zu bytes) to disk.",
                        isAtlas ? "Atlas" : "Texture2D", targetPath.c_str(), len);
                    Logger::Log(buf);
                }
            }
        }
    }

    struct SpriteDataEntry {
        std::string name;
        int32_t x = 0;
        int32_t y = 0;
        int32_t width = 0;
        int32_t height = 0;
        int32_t borderLeft = 0;
        int32_t borderRight = 0;
        int32_t borderTop = 0;
        int32_t borderBottom = 0;
        int32_t paddingLeft = 0;
        int32_t paddingRight = 0;
        int32_t paddingTop = 0;
        int32_t paddingBottom = 0;
    };

    static bool ReadSpriteListInternal(void* pAtlas, std::vector<SpriteDataEntry>& outSprites) {
        if (!pAtlas) return false;
        ResolveUnityMethods();
        void** pElements = nullptr;
        int32_t size = 0;
        if (!SafeGetSpriteListHeader(pAtlas, &pElements, &size) || !pElements || size <= 0) {
            return false;
        }

        for (int32_t i = 0; i < size; ++i) {
            void* pSprite = nullptr;
            if (!SafeReadPtr(&pElements[i], &pSprite) || !pSprite) continue;

            Il2CppString* sName = nullptr;
            int32_t x = 0, y = 0, w = 0, h = 0, bl = 0, br = 0, bt = 0, bb = 0;
            int32_t pl = 0, pr = 0, pt = 0, pb = 0;
            if (SafeReadSpriteItem(pSprite, &sName, &x, &y, &w, &h, &bl, &br, &bt, &bb, &pl, &pr, &pt, &pb)) {
                SpriteDataEntry entry;
                entry.name = sName ? Il2CppUtils::Il2CppStringToUtf8(sName) : "";
                entry.x = x;
                entry.y = y;
                entry.width = w;
                entry.height = h;
                entry.borderLeft = bl;
                entry.borderRight = br;
                entry.borderTop = bt;
                entry.borderBottom = bb;
                entry.paddingLeft = pl;
                entry.paddingRight = pr;
                entry.paddingTop = pt;
                entry.paddingBottom = pb;
                outSprites.push_back(entry);
            }
        }
        return true;
    }

    bool DumpAtlasData(void* pAtlas, const std::string& atlasName) {
        if (!pAtlas || atlasName.empty()) return false;

        if (HasReplacement(atlasName, true /* isAtlas */, pAtlas)) {
            return true;
        }

        std::string rawBundle;
        uint32_t liveCrc = 0;
        bool isCustom = false;
        std::string bundleStem = DeduceAssetBundleInfo(pAtlas, atlasName, &rawBundle, &liveCrc, &isCustom);

        if (isCustom) {
            return false;
        }

        std::string effectiveStem = !bundleStem.empty() ? bundleStem : ExtractBundleStem(atlasName);
        if (effectiveStem.empty()) effectiveStem = "atlas";

        std::string outDir = GetDumpedTextureAtlasDir() + "/" + effectiveStem;
        std::string jsonPath = outDir + "/" + atlasName + ".json";

        DWORD attr = GetFileAttributesA(jsonPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            g_dumpedAtlasJsons.insert(jsonPath);
            return true; // Already dumped to disk
        }

        {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            if (g_dumpedAtlasJsons.find(jsonPath) != g_dumpedAtlasJsons.end()) {
                return true; // Already dumped
            }
            g_dumpedAtlasJsons.insert(jsonPath);
        }

        std::vector<SpriteDataEntry> sprites;
        if (!ReadSpriteListInternal(pAtlas, sprites) || sprites.empty()) {
            return false;
        }

        std::error_code ec;
        std::filesystem::path p(jsonPath);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }

        std::ofstream file(jsonPath);
        if (!file.is_open()) return false;

        file << "{\n";
        file << "  \"atlas_name\": \"" << atlasName << "\",\n";
        file << "  \"sprites\": [\n";
        for (size_t i = 0; i < sprites.size(); ++i) {
            const auto& sp = sprites[i];
            file << "    {\n";
            file << "      \"name\": \"" << sp.name << "\",\n";
            file << "      \"x\": " << sp.x << ",\n";
            file << "      \"y\": " << sp.y << ",\n";
            file << "      \"width\": " << sp.width << ",\n";
            file << "      \"height\": " << sp.height << ",\n";
            file << "      \"border\": [" << sp.borderLeft << ", " << sp.borderTop << ", " << sp.borderRight << ", " << sp.borderBottom << "],\n";
            file << "      \"padding\": [" << sp.paddingLeft << ", " << sp.paddingTop << ", " << sp.paddingRight << ", " << sp.paddingBottom << "]\n";
            file << "    }" << (i + 1 < sprites.size() ? ",\n" : "\n");
        }
        file << "  ]\n";
        file << "}\n";
        file.close();

        std::string mHash;
        if (!rawBundle.empty()) mHash = QueryManifestHash(rawBundle);
        if (mHash.empty() && !atlasName.empty()) mHash = QueryManifestHash(atlasName);
        if (liveCrc == 0 && !mHash.empty()) {
            liveCrc = ManifestHashToCRC(mHash);
        }
        if (liveCrc == 0 && !sprites.empty()) {
            std::string spriteDump;
            for (const auto& sp : sprites) {
                spriteDump += sp.name + ":" + std::to_string(sp.x) + "," + std::to_string(sp.y) + ";";
            }
            liveCrc = ComputeCRC32((const uint8_t*)spriteDump.data(), spriteDump.size());
        }
        if (pAtlas && (liveCrc != 0 || !mHash.empty())) {
            ObjectIdentity atlasId = GetObjectIdentity(pAtlas);
            UpdateCachedBundleCrc(pAtlas, atlasId, liveCrc, mHash);
        }
        std::string bundleNameForMeta = !rawBundle.empty() ? rawBundle : atlasName;
        EnsureBundleMetaFile(outDir, effectiveStem, bundleNameForMeta, liveCrc, mHash);

        char buf[256];
        snprintf(buf, sizeof(buf), "[Texture] Successfully dumped atlas JSON '%s' (%zu sprites) to disk.", jsonPath.c_str(), sprites.size());
        Logger::Log(buf);
        return true;
    }

    struct SpriteOverride {
        bool hasX = false, hasY = false, hasW = false, hasH = false;
        int32_t x = 0, y = 0, width = 0, height = 0;
        bool hasBL = false, hasBR = false, hasBT = false, hasBB = false;
        int32_t borderLeft = 0, borderRight = 0, borderTop = 0, borderBottom = 0;
    };

    static std::unordered_map<std::string, SpriteOverride> ParseAtlasSpriteOverrides(const std::string& content) {
        std::unordered_map<std::string, SpriteOverride> overrides;
        size_t scanPos = 0;
        size_t spritesKey = JsonUtils::FindKeyValuePos(content, "sprites");
        if (spritesKey != std::string::npos && spritesKey < content.size() && content[spritesKey] == '[') {
            scanPos = spritesKey + 1;
        } else {
            size_t arrOpen = content.find('[');
            if (arrOpen != std::string::npos) scanPos = arrOpen + 1;
        }

        size_t i = scanPos;
        while (i < content.size()) {
            char c = content[i];
            if (c == '"') {
                size_t closeQ = JsonUtils::FindClosingQuote(content, i + 1);
                if (closeQ == std::string::npos) break;
                i = closeQ + 1;
                continue;
            }
            if (c == ']') {
                break;
            }
            if (c == '{') {
                size_t objEnd = JsonUtils::FindMatchingContainerEnd(content, i, '{', '}');
                if (objEnd == std::string::npos) break;

                std::string block = content.substr(i, objEnd - i);
                i = objEnd;

                std::string spName = JsonUtils::ExtractStringField(block, "name");
                if (spName.empty()) continue;

                SpriteOverride ov;
                ov.hasX = JsonUtils::ExtractIntField(block, "x", ov.x);
                ov.hasY = JsonUtils::ExtractIntField(block, "y", ov.y);
                ov.hasW = JsonUtils::ExtractIntField(block, "width", ov.width);
                ov.hasH = JsonUtils::ExtractIntField(block, "height", ov.height);

                // Parse "border": [borderLeft, borderTop, borderRight, borderBottom] emitted by DumpAtlasData
                size_t borderArrPos = JsonUtils::FindKeyValuePos(block, "border");
                if (borderArrPos != std::string::npos && borderArrPos < block.size() && block[borderArrPos] == '[') {
                    size_t arrEnd = block.find(']', borderArrPos + 1);
                    if (arrEnd != std::string::npos) {
                        std::string arrStr = block.substr(borderArrPos + 1, arrEnd - borderArrPos - 1);
                        std::stringstream arrSs(arrStr);
                        std::string item;
                        int32_t vals[4] = { 0, 0, 0, 0 };
                        int count = 0;
                        while (count < 4 && std::getline(arrSs, item, ',')) {
                            try {
                                vals[count] = std::stoi(item);
                                ++count;
                            } catch (...) {
                                break;
                            }
                        }
                        if (count == 4) {
                            ov.borderLeft = vals[0];
                            ov.borderTop = vals[1];
                            ov.borderRight = vals[2];
                            ov.borderBottom = vals[3];
                            ov.hasBL = ov.hasBT = ov.hasBR = ov.hasBB = true;
                        }
                    }
                }

                // Also honor explicit scalar border keys if specified
                if (JsonUtils::ExtractIntField(block, "borderLeft", ov.borderLeft)) ov.hasBL = true;
                if (JsonUtils::ExtractIntField(block, "borderRight", ov.borderRight)) ov.hasBR = true;
                if (JsonUtils::ExtractIntField(block, "borderTop", ov.borderTop)) ov.hasBT = true;
                if (JsonUtils::ExtractIntField(block, "borderBottom", ov.borderBottom)) ov.hasBB = true;

                overrides[spName] = ov;
                continue;
            }
            ++i;
        }
        return overrides;
    }

    void ApplyAtlasOverrides(void* pAtlas, const std::string& atlasName) {
        if (!pAtlas || atlasName.empty()) return;

        std::string jsonPath = FindReplacementJsonPath(atlasName, pAtlas);
        if (jsonPath.empty()) return;

        std::string content;
        std::string err;
        JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(jsonPath, content, &err, '{');
        if (st != JsonUtils::LoadStatus::Ok) {
            if (st == JsonUtils::LoadStatus::Invalid) {
                Log("[JsonLinter] Rejected malformed JSON '%s': %s\n", jsonPath.c_str(), err.c_str());
            }
            return;
        }

        auto overrides = ParseAtlasSpriteOverrides(content);
        if (overrides.empty()) return;

        ResolveUnityMethods();

        void** pElements = nullptr;
        int32_t size = 0;
        if (!SafeGetSpriteListHeader(pAtlas, &pElements, &size) || !pElements || size <= 0) {
            return;
        }

        bool modified = false;

        for (int32_t i = 0; i < size; ++i) {
            void* pSprite = nullptr;
            if (!SafeReadPtr(&pElements[i], &pSprite) || !pSprite) continue;

            Il2CppString* sName = nullptr;
            int32_t curX = 0, curY = 0, curW = 0, curH = 0, bl = 0, br = 0, bt = 0, bb = 0;
            int32_t pl = 0, pr = 0, pt = 0, pb = 0;
            if (!SafeReadSpriteItem(pSprite, &sName, &curX, &curY, &curW, &curH, &bl, &br, &bt, &bb, &pl, &pr, &pt, &pb)) continue;

            std::string spName = sName ? Il2CppUtils::Il2CppStringToUtf8(sName) : "";
            if (spName.empty()) continue;

            auto itOv = overrides.find(spName);
            if (itOv == overrides.end()) continue;
            const SpriteOverride& ov = itOv->second;

            int32_t newX = ov.hasX ? ov.x : curX;
            int32_t newY = ov.hasY ? ov.y : curY;
            int32_t newW = ov.hasW ? ov.width : curW;
            int32_t newH = ov.hasH ? ov.height : curH;

            if (newX != curX || newY != curY || newW != curW || newH != curH) {
                SafeWriteSpriteItemRect(pSprite, newX, newY, newW, newH);
                modified = true;
            }

            int32_t newBL = ov.hasBL ? ov.borderLeft : bl;
            int32_t newBR = ov.hasBR ? ov.borderRight : br;
            int32_t newBT = ov.hasBT ? ov.borderTop : bt;
            int32_t newBB = ov.hasBB ? ov.borderBottom : bb;

            if (newBL != bl || newBR != br || newBT != bt || newBB != bb) {
                SafeWriteSpriteItemBorders(pSprite, newBL, newBR, newBT, newBB);
                modified = true;
            }
        }

        if (modified) {
            if (pMarkSpriteListAsChanged) {
                SafeCallMarkSpriteListChanged(pMarkSpriteListAsChanged, pAtlas);
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "[Texture] Applied sprite UV overrides for atlas '%s'.", atlasName.c_str());
            Logger::Log(buf);
        }
    }

    size_t GetLoadedTextureCount() {
        std::shared_lock<std::shared_mutex> lock(g_textureMutex);
        return g_cachedTexturesByPath.size();
    }

    size_t GetDumpedTextureCount() {
        std::lock_guard<std::mutex> lock(g_dumpStateMutex);
        return g_dumpedAtlasTextures.size() + g_dumpedTexture2DTextures.size();
    }
}
