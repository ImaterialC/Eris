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

    bool HasReplacement(const std::string& name, bool isAtlas = false);
    void* GetReplacementTexture(const std::string& name, bool isAtlas = false);
    bool IsObjectAlive(void* obj);

    void RegisterAtlas(const std::string& name, void* pTexture = nullptr);
    bool IsAtlas(const std::string& name, void* pTexture = nullptr);

    void DumpTexture(void* pTexture, const std::string& name, bool isAtlas = false);
    bool DumpAtlasData(void* pAtlas, const std::string& atlasName);
    void ApplyAtlasOverrides(void* pAtlas, const std::string& atlasName);

    size_t GetLoadedTextureCount();
    size_t GetDumpedTextureCount();
}
