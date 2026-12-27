#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>
#include <mutex>
#include "il2cpp/il2cpp_api.h"

namespace TextureManager {
    bool Init();
    void Reload();
    void Shutdown(bool waitForWorker = true);

    // UnityEngine.Object identity snapshot to prevent stale pointer reuse across GC/Unload
    struct ObjectIdentity {
        void* klass = nullptr;
        void* cachedPtr = nullptr;
        int32_t instanceId = 0;

        bool IsValid() const {
            return klass != nullptr && cachedPtr != nullptr;
        }

        bool Matches(const ObjectIdentity& other) const {
            if (!IsValid() || !other.IsValid()) return false;
            if (klass != other.klass) return false;
            if (cachedPtr != other.cachedPtr) return false;
            if (instanceId != 0 && other.instanceId != 0 && instanceId != other.instanceId) return false;
            return true;
        }
    };

    ObjectIdentity GetObjectIdentity(void* obj);
    bool MatchesObjectIdentity(void* obj, const ObjectIdentity& expected);

    // Bundle Context Tagging (Strategy 4)
    void RegisterCachePathMapping(const std::string& fullPath, const std::string& logicalName);
    void RegisterCacheHashMapping(const std::string& hash, const std::string& logicalName);
    std::string ResolveLogicalBundleName(const std::string& pathOrHash);
    void RegisterAssetBundle(void* pAssetBundle, const std::string& bundleName, uint32_t crc = 0, bool isCustom = false);
    void UnregisterAssetBundle(void* pAssetBundle);
    void RegisterAssetOrigin(void* pAsset, const std::string& bundleName, uint32_t crc = 0, bool isCustom = false);
    void RegisterAssetOriginFromBundle(void* pAsset, void* pAssetBundle);
    void InheritOrigin(void* pParent, void* pChild);
    std::string GetAssetBundleScope(void* pAsset, uint32_t* pOutCrc = nullptr);
    std::string GetAssetBundleInfo(void* pAsset, std::string* pOutRawName = nullptr, uint32_t* pOutCrc = nullptr, bool* pOutIsCustom = nullptr);
    std::string DeduceAssetBundleInfo(void* pAsset, const std::string& assetName, std::string* pOutRawName = nullptr, uint32_t* pOutCrc = nullptr, bool* pOutIsCustom = nullptr);

    bool HasReplacement(const std::string& name, bool isAtlas = false, void* pAsset = nullptr);
    void* GetReplacementTexture(const std::string& name, bool isAtlas = false, void* pAsset = nullptr);
    bool IsObjectAlive(void* obj);
    bool IsReplacementTexture(void* pTexture);
    void RegisterReplacementTexture(void* pTexture);

    void RegisterAtlas(const std::string& name, void* pTexture = nullptr);
    bool IsAtlas(const std::string& name, void* pTexture = nullptr);

    void DumpTexture(void* pTexture, const std::string& name, bool isAtlas = false);
    bool DumpAtlasData(void* pAtlas, const std::string& atlasName);
    void ApplyAtlasOverrides(void* pAtlas, const std::string& atlasName);

    size_t GetLoadedTextureCount();
    size_t GetDumpedTextureCount();
}
