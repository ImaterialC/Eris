#include "bundle_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/bundle_mgr.h"
#include "translation/texture_mgr.h"
#include "translation/translation_mgr.h"
#include "config.h"
#include "logger.h"
#include "platform.h"
#include <atomic>
#include <string>

namespace BundleHook {
    static std::atomic<void*> s_assetManagerInstance{ nullptr };
    // Cute.AssetManager.BuildAssetLocalCachePath(string, bool, bool, bool)
    typedef Il2CppString* (*BuildAssetLocalCachePathFn)(Il2CppString* assetName, bool isPrein, bool isNameOnly, bool isSaveForDl, const void* method);
    static BuildAssetLocalCachePathFn o_BuildAssetLocalCachePath = nullptr;

    // Cute.AssetManager.AssetNameToCryptAtRelease(string)
    typedef Il2CppString* (*AssetNameToCryptAtReleaseFn)(Il2CppString* assetName, const void* method);
    static AssetNameToCryptAtReleaseFn o_AssetNameToCryptAtRelease = nullptr;

    // Cute.AssetManager.AssetFileExists(string)
    typedef bool (*AssetFileExistsInstanceFn)(void* this_ptr, Il2CppString* assetName, const void* method);
    static AssetFileExistsInstanceFn o_AssetFileExistsInstance = nullptr;

    // UnityEngine.AssetBundle.LoadFromFile_Internal(string, uint, ulong)
    typedef void* (*LoadFromFileInternalFn)(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method);
    static LoadFromFileInternalFn o_LoadFromFileInternal = nullptr;

    // UnityEngine.AssetBundle.LoadAssetWithSubAssets_Internal(string, Type)
    typedef void* (*LoadAssetWithSubAssetsInternalFn)(void* this_ptr, Il2CppString* name, void* type, const void* method);
    static LoadAssetWithSubAssetsInternalFn o_LoadAssetWithSubAssetsInternal = nullptr;

    // UnityEngine.AssetBundle.Unload(bool) / UnloadAsync(bool)
    typedef void (*AssetBundleUnloadFn)(void* this_ptr, bool unloadAllLoadedObjects, const void* method);
    static AssetBundleUnloadFn o_AssetBundleUnload = nullptr;
    typedef void* (*AssetBundleUnloadAsyncFn)(void* this_ptr, bool unloadAllLoadedObjects, const void* method);
    static AssetBundleUnloadAsyncFn o_AssetBundleUnloadAsync = nullptr;

    // CriWare.CriManaMovieMaterial.set_moviePath(string)
    typedef void (*SetMoviePathFn)(void* this_ptr, Il2CppString* value, const void* method);
    static SetMoviePathFn o_SetMoviePath = nullptr;

    // CriMana.Player.SetFile(CriFsBinder, string, Player.SetMode)
    typedef bool (*PlayerSetFileFn)(void* this_ptr, void* binder, Il2CppString* moviePath, int32_t setMode, const void* method);
    static PlayerSetFileFn o_PlayerSetFile = nullptr;

    static void TryTrackMovieAsset(const std::string& pathOrName) {
        if (pathOrName.empty()) return;
        std::string lower = pathOrName;
        for (char& c : lower) {
            c = (char)std::tolower((unsigned char)c);
        }

        size_t idStart = std::string::npos;
        size_t pos1 = lower.find("storydata_movie_");
        if (pos1 != std::string::npos) {
            idStart = pos1 + 16;
        } else {
            size_t pos2 = lower.find("movie_");
            if (pos2 != std::string::npos) {
                idStart = pos2 + 6;
            }
        }
        if (idStart == std::string::npos || idStart >= pathOrName.size()) return;
        if (!isdigit((unsigned char)pathOrName[idStart])) return;

        size_t idEnd = idStart;
        while (idEnd < pathOrName.size() && isdigit((unsigned char)pathOrName[idEnd])) {
            ++idEnd;
        }
        std::string movieIdStr = pathOrName.substr(idStart, idEnd - idStart);
        if (!movieIdStr.empty()) {
            try {
                int movieId = std::stoi(movieIdStr);
                if (movieId > 0 && movieId != Translation::GetActiveMovieId()) {
                    Translation::SetActiveMovieId(movieId);
                    char buf[160];
                    snprintf(buf, sizeof(buf), "[Bundle] Active movie ID set to %d (has subtitles: %s)",
                             movieId, Translation::HasMovieSubtitles(movieId) ? "yes" : "no");
                    Logger::Log(buf);
                }
            } catch (...) {}
        }
    }

    static Il2CppString* Hook_AssetNameToCryptAtRelease(Il2CppString* assetName, const void* method) {
        Il2CppString* result = o_AssetNameToCryptAtRelease ? o_AssetNameToCryptAtRelease(assetName, method) : nullptr;
        if (assetName && result) {
            std::string inName = Il2CppUtils::Il2CppStringToUtf8(assetName);
            std::string cryptName = Il2CppUtils::Il2CppStringToUtf8(result);
            if (!inName.empty() && !cryptName.empty()) {
                TextureManager::RegisterCacheHashMapping(cryptName, inName);
            }
        }
        return result;
    }

    static Il2CppString* Hook_BuildAssetLocalCachePath(Il2CppString* assetName, bool isPrein, bool isNameOnly, bool isSaveForDl, const void* method) {
        std::string nameUtf8;
        if (assetName) {
            nameUtf8 = Il2CppUtils::Il2CppStringToUtf8(assetName);
            if (!nameUtf8.empty()) {
                TryTrackMovieAsset(nameUtf8);
                if (Config::Current.enable_bundle_redirection) {
                    std::string overridePath;
                    if (BundleManager::HasOverride(nameUtf8, overridePath)) {
                        char buf[512];
                        snprintf(buf, sizeof(buf), "[Bundle] Redirecting cache path for '%s' -> '%s'", nameUtf8.c_str(), overridePath.c_str());
                        Logger::Log(buf);
                        Il2CppString* retStr = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                        if (retStr) return retStr;
                    }
                }
            }
        }
        Il2CppString* result = o_BuildAssetLocalCachePath ? o_BuildAssetLocalCachePath(assetName, isPrein, isNameOnly, isSaveForDl, method) : nullptr;
        if (result && !nameUtf8.empty()) {
            std::string pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(result);
            if (!pathUtf8.empty()) {
                TextureManager::RegisterCachePathMapping(pathUtf8, nameUtf8);
            }
        }
        return result;
    }

    static bool Hook_AssetFileExists_Instance(void* this_ptr, Il2CppString* assetName, const void* method) {
        if (this_ptr) {
            s_assetManagerInstance.store(this_ptr, std::memory_order_release);
        }
        if (assetName) {
            std::string nameUtf8 = Il2CppUtils::Il2CppStringToUtf8(assetName);
            if (!nameUtf8.empty()) {
                TryTrackMovieAsset(nameUtf8);
                if (Config::Current.enable_bundle_redirection) {
                    std::string overridePath;
                    if (BundleManager::HasOverride(nameUtf8, overridePath)) {
                        return true;
                    }
                }
            }
        }
        return o_AssetFileExistsInstance ? o_AssetFileExistsInstance(this_ptr, assetName, method) : false;
    }

    static void* Hook_LoadFromFileInternal(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method) {
        std::string pathUtf8;
        if (path) {
            pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(path);
        }
        if (!pathUtf8.empty()) {
            TryTrackMovieAsset(pathUtf8);
        }
        bool isCustom = false;
        if (!pathUtf8.empty()) {
            isCustom = BundleManager::IsCustomPath(pathUtf8) ||
                       pathUtf8.find("/translations/") != std::string::npos ||
                       pathUtf8.find("\\translations\\") != std::string::npos;
        }
        if (Config::Current.enable_bundle_redirection && !pathUtf8.empty()) {
            std::string overridePath;
            if (BundleManager::HasOverride(pathUtf8, overridePath)) {
                char buf[512];
                snprintf(buf, sizeof(buf), "[Bundle] AssetBundle.LoadFromFile redirecting '%s' -> '%s' (CRC bypass)", pathUtf8.c_str(), overridePath.c_str());
                Logger::Log(buf);
                Il2CppString* newPath = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                if (newPath) {
                    path = newPath;
                    crc = 0; // Bypass CRC validation for customized AssetBundles
                    isCustom = true;
                }
            } else if (isCustom) {
                crc = 0; // Bypass CRC validation for any file from translations/
            }
        }
        void* result = o_LoadFromFileInternal ? o_LoadFromFileInternal(path, crc, offset, method) : nullptr;
        if (result && !pathUtf8.empty()) {
            std::string logicalName = TextureManager::ResolveLogicalBundleName(pathUtf8);
            std::string bundleToRegister = !logicalName.empty() ? logicalName : pathUtf8;
            TextureManager::RegisterAssetBundle(result, bundleToRegister, crc, isCustom);
        }
        return result;
    }

    static void* Hook_LoadAssetWithSubAssetsInternal(void* this_ptr, Il2CppString* name, void* type, const void* method) {
        void* result = o_LoadAssetWithSubAssetsInternal ? o_LoadAssetWithSubAssetsInternal(this_ptr, name, type, method) : nullptr;
        if (result && this_ptr) {
            uintptr_t len = 0;
            if (SafeReadMemory((const void*)((uintptr_t)result + 24), &len) && len > 0 && len < 10000) {
                void** items = (void**)((uintptr_t)result + 32);
                for (uintptr_t i = 0; i < len; ++i) {
                    void* item = nullptr;
                    if (SafeReadPtr(&items[i], &item) && item) {
                        TextureManager::RegisterAssetOriginFromBundle(item, this_ptr);
                    }
                }
            }
        }
        return result;
    }

    static void Hook_AssetBundleUnload(void* this_ptr, bool unloadAllLoadedObjects, const void* method) {
        if (this_ptr) {
            TextureManager::UnregisterAssetBundle(this_ptr);
        }
        if (o_AssetBundleUnload) {
            o_AssetBundleUnload(this_ptr, unloadAllLoadedObjects, method);
        }
    }

    static void* Hook_AssetBundleUnloadAsync(void* this_ptr, bool unloadAllLoadedObjects, const void* method) {
        if (this_ptr) {
            TextureManager::UnregisterAssetBundle(this_ptr);
        }
        return o_AssetBundleUnloadAsync ? o_AssetBundleUnloadAsync(this_ptr, unloadAllLoadedObjects, method) : nullptr;
    }

    static Il2CppString* RedirectMoviePathIfOverridden(Il2CppString* pathStr, const char* tag) {
        if (!pathStr) return pathStr;
        std::string pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(pathStr);
        if (!pathUtf8.empty()) {
            TryTrackMovieAsset(pathUtf8);
            if (Config::Current.enable_bundle_redirection) {
                std::string overridePath;
                if (BundleManager::HasOverride(pathUtf8, overridePath)) {
                    char buf[512];
                    snprintf(buf, sizeof(buf), "[Bundle] %s redirecting '%s' -> '%s'", tag, pathUtf8.c_str(), overridePath.c_str());
                    Logger::Log(buf);
                    Il2CppString* newStr = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                    if (newStr) return newStr;
                }
            }
        }
        return pathStr;
    }

    static void Hook_SetMoviePath(void* this_ptr, Il2CppString* value, const void* method) {
        value = RedirectMoviePathIfOverridden(value, "CriManaMovieMaterial");
        if (o_SetMoviePath) {
            o_SetMoviePath(this_ptr, value, method);
        }
    }

    static bool Hook_PlayerSetFile(void* this_ptr, void* binder, Il2CppString* moviePath, int32_t setMode, const void* method) {
        moviePath = RedirectMoviePathIfOverridden(moviePath, "CriMana.Player.SetFile");
        return o_PlayerSetFile ? o_PlayerSetFile(this_ptr, binder, moviePath, setMode, method) : false;
    }

    void* GetAssetManagerInstance() {
        return s_assetManagerInstance.load(std::memory_order_acquire);
    }

    bool Install() {
        BundleManager::Init();

        // 1. Hook Cute.AssetManager
        Il2CppClass* assetMgrClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Cute", "AssetManager");
        void* pBuildPath = Il2CppUtils::GetMethodAddr(assetMgrClass, "BuildAssetLocalCachePath", 4);
        if (pBuildPath) {
            if (Hook::CreateHook(pBuildPath, (void*)Hook_BuildAssetLocalCachePath, (void**)&o_BuildAssetLocalCachePath)) {
                Logger::Log("[Bundle] Successfully hooked Cute.AssetManager.BuildAssetLocalCachePath!");
            }
        }

        void* pCrypt = Il2CppUtils::GetMethodAddr(assetMgrClass, "AssetNameToCryptAtRelease", 1);
        if (pCrypt) {
            if (Hook::CreateHook(pCrypt, (void*)Hook_AssetNameToCryptAtRelease, (void**)&o_AssetNameToCryptAtRelease)) {
                Logger::Log("[Bundle] Successfully hooked Cute.AssetManager.AssetNameToCryptAtRelease!");
            }
        }

        void* pFileExists = Il2CppUtils::GetMethodAddr(assetMgrClass, "AssetFileExists", 1);
        if (pFileExists) {
            if (Hook::CreateHook(pFileExists, (void*)Hook_AssetFileExists_Instance, (void**)&o_AssetFileExistsInstance)) {
                Logger::Log("[Bundle] Successfully hooked Cute.AssetManager.AssetFileExists!");
            }
        }

        // 2. Hook UnityEngine.AssetBundle.LoadFromFile_Internal
        void* pLoadFromFile = Il2CppUtils::GetMethodAddr("UnityEngine.AssetBundleModule.dll", "UnityEngine", "AssetBundle", "LoadFromFile_Internal", 3);
        if (!pLoadFromFile) {
            pLoadFromFile = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "AssetBundle", "LoadFromFile_Internal", 3);
        }
        if (pLoadFromFile) {
            if (Hook::CreateHook(pLoadFromFile, (void*)Hook_LoadFromFileInternal, (void**)&o_LoadFromFileInternal)) {
                Logger::Log("[Bundle] Successfully hooked UnityEngine.AssetBundle.LoadFromFile_Internal!");
            }
        }

        // 2b. Hook UnityEngine.AssetBundle.LoadAssetWithSubAssets_Internal
        void* pLoadAssetWithSub = Il2CppUtils::GetMethodAddr("UnityEngine.AssetBundleModule.dll", "UnityEngine", "AssetBundle", "LoadAssetWithSubAssets_Internal", 2);
        if (!pLoadAssetWithSub) {
            pLoadAssetWithSub = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "AssetBundle", "LoadAssetWithSubAssets_Internal", 2);
        }
        if (pLoadAssetWithSub) {
            if (Hook::CreateHook(pLoadAssetWithSub, (void*)Hook_LoadAssetWithSubAssetsInternal, (void**)&o_LoadAssetWithSubAssetsInternal)) {
                Logger::Log("[Bundle] Successfully hooked UnityEngine.AssetBundle.LoadAssetWithSubAssets_Internal!");
            }
        }

        // 2c. Hook UnityEngine.AssetBundle.Unload(bool) & UnloadAsync(bool) to evict freed bundle pointers
        auto resolveAssetBundleMethod = [](const char* methodName, int argCount) -> void* {
            void* p = Il2CppUtils::GetMethodAddr("UnityEngine.AssetBundleModule.dll", "UnityEngine", "AssetBundle", methodName, argCount);
            if (!p) {
                p = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "AssetBundle", methodName, argCount);
            }
            return p;
        };
        if (void* pUnload = resolveAssetBundleMethod("Unload", 1)) {
            if (Hook::CreateHook(pUnload, (void*)Hook_AssetBundleUnload, (void**)&o_AssetBundleUnload)) {
                Logger::Log("[Bundle] Successfully hooked UnityEngine.AssetBundle.Unload!");
            }
        }
        if (void* pUnloadAsync = resolveAssetBundleMethod("UnloadAsync", 1)) {
            if (Hook::CreateHook(pUnloadAsync, (void*)Hook_AssetBundleUnloadAsync, (void**)&o_AssetBundleUnloadAsync)) {
                Logger::Log("[Bundle] Successfully hooked UnityEngine.AssetBundle.UnloadAsync!");
            }
        }

        // 3. Hook CriWare.CriManaMovieMaterial.set_moviePath
        void* pSetMoviePath = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "CriWare", "CriManaMovieMaterial", "set_moviePath", 1);
        if (pSetMoviePath) {
            if (Hook::CreateHook(pSetMoviePath, (void*)Hook_SetMoviePath, (void**)&o_SetMoviePath)) {
                Logger::Log("[Bundle] Successfully hooked CriWare.CriManaMovieMaterial.set_moviePath!");
            }
        }

        // 4. Hook CriMana.Player.SetFile
        void* pPlayerSetFile = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "CriMana", "Player", "SetFile", 3);
        if (pPlayerSetFile) {
            if (Hook::CreateHook(pPlayerSetFile, (void*)Hook_PlayerSetFile, (void**)&o_PlayerSetFile)) {
                Logger::Log("[Bundle] Successfully hooked CriMana.Player.SetFile!");
            }
        }

        return true;
    }
}
