#include "bundle_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/bundle_mgr.h"
#include "config.h"
#include "logger.h"
#include <string>

namespace BundleHook {
    // Cute.AssetManager.BuildAssetLocalCachePath(string, bool, bool, bool)
    typedef Il2CppString* (*BuildAssetLocalCachePathFn)(Il2CppString* assetName, bool isPrein, bool isNameOnly, bool isSaveForDl, const void* method);
    static BuildAssetLocalCachePathFn o_BuildAssetLocalCachePath = nullptr;

    // Cute.AssetManager.AssetFileExists(string)
    typedef bool (*AssetFileExistsFn)(void* this_ptr, Il2CppString* assetName, const void* method);
    static AssetFileExistsFn o_AssetFileExists = nullptr;

    // UnityEngine.AssetBundle.LoadFromFile_Internal(string, uint, ulong)
    typedef void* (*LoadFromFileInternalFn)(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method);
    static LoadFromFileInternalFn o_LoadFromFileInternal = nullptr;

    // CriWare.CriManaMovieMaterial.set_moviePath(string)
    typedef void (*SetMoviePathFn)(void* this_ptr, Il2CppString* value, const void* method);
    static SetMoviePathFn o_SetMoviePath = nullptr;

    // CriMana.Player.SetFile(CriFsBinder, string, Player.SetMode)
    typedef bool (*PlayerSetFileFn)(void* this_ptr, void* binder, Il2CppString* moviePath, int32_t setMode, const void* method);
    static PlayerSetFileFn o_PlayerSetFile = nullptr;

    static Il2CppString* Hook_BuildAssetLocalCachePath(Il2CppString* assetName, bool isPrein, bool isNameOnly, bool isSaveForDl, const void* method) {
        if (Config::Current.enable_bundle_redirection && assetName && assetName->length > 0) {
            std::string nameUtf8 = Il2CppUtils::Il2CppStringToUtf8(assetName);
            std::string overridePath;
            if (BundleManager::HasOverride(nameUtf8, overridePath)) {
                char buf[512];
                snprintf(buf, sizeof(buf), "[Bundle] Redirecting cache path for '%s' -> '%s'", nameUtf8.c_str(), overridePath.c_str());
                Logger::Log(buf);
                Il2CppString* retStr = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                if (retStr) return retStr;
            }
        }
        return o_BuildAssetLocalCachePath ? o_BuildAssetLocalCachePath(assetName, isPrein, isNameOnly, isSaveForDl, method) : nullptr;
    }

    static bool Hook_AssetFileExists(void* this_ptr, Il2CppString* assetName, const void* method) {
        if (Config::Current.enable_bundle_redirection && assetName && assetName->length > 0) {
            std::string nameUtf8 = Il2CppUtils::Il2CppStringToUtf8(assetName);
            std::string overridePath;
            if (BundleManager::HasOverride(nameUtf8, overridePath)) {
                return true;
            }
        }
        return o_AssetFileExists ? o_AssetFileExists(this_ptr, assetName, method) : false;
    }

    static void* Hook_LoadFromFileInternal(Il2CppString* path, uint32_t crc, uint64_t offset, const void* method) {
        if (Config::Current.enable_bundle_redirection && path && path->length > 0) {
            std::string pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(path);
            std::string overridePath;
            if (BundleManager::HasOverride(pathUtf8, overridePath)) {
                char buf[512];
                snprintf(buf, sizeof(buf), "[Bundle] AssetBundle.LoadFromFile redirecting '%s' -> '%s' (CRC bypass)", pathUtf8.c_str(), overridePath.c_str());
                Logger::Log(buf);
                path = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                crc = 0; // Bypass CRC validation for customized AssetBundles
            } else if (BundleManager::IsCustomPath(pathUtf8)) {
                crc = 0; // Bypass CRC validation for any file from translations/
            }
        }
        return o_LoadFromFileInternal ? o_LoadFromFileInternal(path, crc, offset, method) : nullptr;
    }

    static void Hook_SetMoviePath(void* this_ptr, Il2CppString* value, const void* method) {
        if (Config::Current.enable_bundle_redirection && value && value->length > 0) {
            std::string pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(value);
            std::string overridePath;
            if (BundleManager::HasOverride(pathUtf8, overridePath)) {
                char buf[512];
                snprintf(buf, sizeof(buf), "[Bundle] CriManaMovieMaterial redirecting '%s' -> '%s'", pathUtf8.c_str(), overridePath.c_str());
                Logger::Log(buf);
                Il2CppString* newStr = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                if (newStr) value = newStr;
            }
        }
        if (o_SetMoviePath) {
            o_SetMoviePath(this_ptr, value, method);
        }
    }

    static bool Hook_PlayerSetFile(void* this_ptr, void* binder, Il2CppString* moviePath, int32_t setMode, const void* method) {
        if (Config::Current.enable_bundle_redirection && moviePath && moviePath->length > 0) {
            std::string pathUtf8 = Il2CppUtils::Il2CppStringToUtf8(moviePath);
            std::string overridePath;
            if (BundleManager::HasOverride(pathUtf8, overridePath)) {
                char buf[512];
                snprintf(buf, sizeof(buf), "[Bundle] CriMana.Player.SetFile redirecting '%s' -> '%s'", pathUtf8.c_str(), overridePath.c_str());
                Logger::Log(buf);
                Il2CppString* newStr = Il2CppUtils::Utf8ToIl2CppString(overridePath);
                if (newStr) moviePath = newStr;
            }
        }
        return o_PlayerSetFile ? o_PlayerSetFile(this_ptr, binder, moviePath, setMode, method) : false;
    }

    bool Install() {
        BundleManager::Init();

        // 1. Hook Cute.AssetManager
        void* pBuildPath = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Cute", "AssetManager", "BuildAssetLocalCachePath", 4);
        if (pBuildPath) {
            if (Hook::CreateHook(pBuildPath, (void*)Hook_BuildAssetLocalCachePath, (void**)&o_BuildAssetLocalCachePath)) {
                Logger::Log("[Bundle] Successfully hooked Cute.AssetManager.BuildAssetLocalCachePath!");
            }
        }

        void* pFileExists = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Cute", "AssetManager", "AssetFileExists", 1);
        if (pFileExists) {
            if (Hook::CreateHook(pFileExists, (void*)Hook_AssetFileExists, (void**)&o_AssetFileExists)) {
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
