#include "hooks/bundle_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <cstdint>
#include <string>

namespace eris::hooks::bundle {

namespace {

using namespace il2cpp;

using BuildAssetLocalCachePathFn = Il2CppString* (*)(Il2CppString* assetName, bool isPrein,
                                                     bool isNameOnly, bool isSaveForDl, const void* method);
using AssetFileExistsFn = bool (*)(void* self, Il2CppString* assetName, const void* method);
using LoadFromFileInternalFn = void* (*)(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method);
using LoadFromFileAsyncInternalFn = void* (*)(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method);
using SetMoviePathFn = void (*)(void* self, Il2CppString* value, const void* method);
using PlayerSetFileFn = bool (*)(void* self, void* binder, Il2CppString* moviePath,
                                 int32_t setMode, const void* method);

BuildAssetLocalCachePathFn o_BuildAssetLocalCachePath = nullptr;
AssetFileExistsFn o_AssetFileExists = nullptr;
LoadFromFileInternalFn o_LoadFromFileInternal = nullptr;
LoadFromFileAsyncInternalFn o_LoadFromFileAsyncInternal = nullptr;
SetMoviePathFn o_SetMoviePath = nullptr;
PlayerSetFileFn o_PlayerSetFile = nullptr;

// NOTE: BundleHook intentionally does NOT inspect or reject UnityFS major versions.
// Data-only AssetBundles (storydata_*, storydata_movie_*, lipsync_love_*, lipsyncothers_gacha_*)
// must swap cleanly with crc=0 regardless of whether their header reports 2018.4.36f1 or 0.0.0.
void RewriteBundleArgs(Il2CppString*& path, uint32_t& crc, const char* callsite) {
    if (!config::Snapshot().enable_bundle_redirection || !path || path->length <= 0) {
        return;
    }
    const std::string pathUtf8 = api::StringToUtf8(path);
    auto& store = data::TranslationStore::Instance();
    std::string overridePath;
    if (store.HasBundleOverride(pathUtf8, overridePath)) {
        log::Debug("[Bundle] %s redirecting '%s' -> '%s' (crc=0).",
                   callsite, pathUtf8.c_str(), overridePath.c_str());
        if (Il2CppString* replaced = api::Utf8ToString(overridePath)) {
            path = replaced;
        }
        crc = 0;
    } else if (store.IsCustomBundlePath(pathUtf8)) {
        crc = 0;
    }
}

Il2CppString* Hook_BuildAssetLocalCachePath(Il2CppString* assetName, bool isPrein,
                                            bool isNameOnly, bool isSaveForDl, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && assetName && assetName->length > 0) {
        const std::string nameUtf8 = api::StringToUtf8(assetName);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(nameUtf8, overridePath)) {
            log::Debug("[Bundle] CachePath redirect '%s' -> '%s'.",
                       nameUtf8.c_str(), overridePath.c_str());
            if (Il2CppString* ret = api::Utf8ToString(overridePath)) {
                return ret;
            }
        }
    }
    return o_BuildAssetLocalCachePath
        ? o_BuildAssetLocalCachePath(assetName, isPrein, isNameOnly, isSaveForDl, method)
        : nullptr;
}

bool Hook_AssetFileExists(void* self, Il2CppString* assetName, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && assetName && assetName->length > 0) {
        const std::string nameUtf8 = api::StringToUtf8(assetName);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(nameUtf8, overridePath)) {
            return true;
        }
    }
    return o_AssetFileExists ? o_AssetFileExists(self, assetName, method) : false;
}

void* Hook_LoadFromFileInternal(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method) {
    RewriteBundleArgs(path, crc, "LoadFromFile_Internal");
    return o_LoadFromFileInternal ? o_LoadFromFileInternal(path, crc, offset, method) : nullptr;
}

void* Hook_LoadFromFileAsyncInternal(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method) {
    RewriteBundleArgs(path, crc, "LoadFromFileAsync_Internal");
    return o_LoadFromFileAsyncInternal ? o_LoadFromFileAsyncInternal(path, crc, offset, method) : nullptr;
}

void Hook_SetMoviePath(void* self, Il2CppString* value, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && value && value->length > 0) {
        const std::string pathUtf8 = api::StringToUtf8(value);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(pathUtf8, overridePath)) {
            log::Debug("[Bundle] CriManaMovieMaterial redirect '%s' -> '%s'.",
                       pathUtf8.c_str(), overridePath.c_str());
            if (Il2CppString* replaced = api::Utf8ToString(overridePath)) {
                value = replaced;
            }
        }
    }
    if (o_SetMoviePath) o_SetMoviePath(self, value, method);
}

bool Hook_PlayerSetFile(void* self, void* binder, Il2CppString* moviePath,
                        int32_t setMode, const void* method) {
    if (config::Snapshot().enable_bundle_redirection && moviePath && moviePath->length > 0) {
        const std::string pathUtf8 = api::StringToUtf8(moviePath);
        std::string overridePath;
        if (data::TranslationStore::Instance().HasBundleOverride(pathUtf8, overridePath)) {
            log::Debug("[Bundle] CriMana.Player.SetFile redirect '%s' -> '%s'.",
                       pathUtf8.c_str(), overridePath.c_str());
            if (Il2CppString* replaced = api::Utf8ToString(overridePath)) {
                moviePath = replaced;
            }
        }
    }
    return o_PlayerSetFile ? o_PlayerSetFile(self, binder, moviePath, setMode, method) : false;
}

}  // namespace

bool Install() {
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Cute", "AssetManager", "BuildAssetLocalCachePath", 4),
                  reinterpret_cast<void*>(&Hook_BuildAssetLocalCachePath),
                  reinterpret_cast<void**>(&o_BuildAssetLocalCachePath),
                  "Cute.AssetManager.BuildAssetLocalCachePath");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Cute", "AssetManager", "AssetFileExists", 1),
                  reinterpret_cast<void*>(&Hook_AssetFileExists),
                  reinterpret_cast<void**>(&o_AssetFileExists),
                  "Cute.AssetManager.AssetFileExists");

    Il2CppClass* abClass = metadata::Layout().assetBundleClass;
    void* pSyncLoad = abClass ? api::GetMethodAddr(abClass, "LoadFromFile_Internal", 3) : nullptr;
    void* pAsyncLoad = abClass ? api::GetMethodAddr(abClass, "LoadFromFileAsync_Internal", 3) : nullptr;

    hook::Install(pSyncLoad,
                  reinterpret_cast<void*>(&Hook_LoadFromFileInternal),
                  reinterpret_cast<void**>(&o_LoadFromFileInternal),
                  "AssetBundle.LoadFromFile_Internal");
    hook::Install(pAsyncLoad,
                  reinterpret_cast<void*>(&Hook_LoadFromFileAsyncInternal),
                  reinterpret_cast<void**>(&o_LoadFromFileAsyncInternal),
                  "AssetBundle.LoadFromFileAsync_Internal");

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "CriWare", "CriManaMovieMaterial", "set_moviePath", 1),
                  reinterpret_cast<void*>(&Hook_SetMoviePath),
                  reinterpret_cast<void**>(&o_SetMoviePath),
                  "CriWare.CriManaMovieMaterial.set_moviePath");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "CriMana", "Player", "SetFile", 3),
                  reinterpret_cast<void*>(&Hook_PlayerSetFile),
                  reinterpret_cast<void**>(&o_PlayerSetFile),
                  "CriMana.Player.SetFile");

    return true;
}

}  // namespace eris::hooks::bundle
