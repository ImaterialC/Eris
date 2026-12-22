#include "texture_mgr.h"
#include "config.h"
#include "il2cpp/il2cpp_utils.h"
#include "logger.h"
#include "platform.h"
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>
#include <mutex>
#include <thread>
#include <atomic>
#include <filesystem>

namespace TextureHook {
    void ClearCache();
}

namespace TextureManager {
    static std::shared_mutex g_textureMutex;
    static std::unordered_map<std::string, void*> g_cachedTexturesByPath;

    static std::unordered_map<std::string, std::string> g_atlasReplacementPngs;
    static std::unordered_map<std::string, std::string> g_atlasReplacementJsons;
    static std::unordered_map<std::string, std::string> g_texture2dReplacementPngs;
    static std::unordered_map<std::string, std::string> g_legacyReplacementPngs;
    static std::unordered_map<std::string, std::string> g_legacyReplacementJsons;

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
    static std::unordered_set<void*> g_knownAtlasTextures;

    void RegisterAtlas(const std::string& name, void* pTexture) {
        std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
        if (!name.empty()) {
            std::string lower = name;
            for (char& c : lower) c = (char)tolower((unsigned char)c);
            g_knownAtlasNames.insert(lower);
        }
        if (pTexture) {
            g_knownAtlasTextures.insert(pTexture);
        }
    }

    bool IsAtlas(const std::string& name, void* pTexture) {
        if (pTexture) {
            std::lock_guard<std::mutex> lock(g_knownAtlasMutex);
            if (g_knownAtlasTextures.find(pTexture) != g_knownAtlasTextures.end()) {
                return true;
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
    static std::mutex g_dumpQueueMutex;
    static std::vector<PendingDump> g_dumpQueue;
    static std::atomic<bool> g_dumpWorkerStarted = false;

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
        __try {
            if (!obj) return false;
            void* cachedPtr = *(void**)((uintptr_t)obj + 0x10);
            return cachedPtr != nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void* SafeCallGetSpriteList(UIAtlasGetSpriteListFn fn, void* pAtlas) {
        __try {
            if (fn && pAtlas) {
                void* res = fn(pAtlas, nullptr);
                if (res) return res;
            }
            if (pAtlas) {
                return *(void**)((uintptr_t)pAtlas + 0x28);
            }
            return nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeGetSpriteListHeader(void* pAtlas, void*** pppElements, int32_t* pSize) {
        __try {
            if (!pAtlas) return false;
            void* pList = SafeCallGetSpriteList(pAtlasGetSpriteList, pAtlas);
            if (!pList) return false;
            void* pItemsArray = *(void**)((uintptr_t)pList + 0x10);
            int32_t size = *(int32_t*)((uintptr_t)pList + 0x18);
            if (!pItemsArray || size <= 0 || size > 10000) return false;
            *pppElements = (void**)((uintptr_t)pItemsArray + 32);
            *pSize = size;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeReadSpriteItem(void* pSprite, Il2CppString** ppName, int32_t* pX, int32_t* pY, int32_t* pW, int32_t* pH,
                                   int32_t* pBL, int32_t* pBR, int32_t* pBT, int32_t* pBB,
                                   int32_t* pPL, int32_t* pPR, int32_t* pPT, int32_t* pPB) {
        __try {
            if (!pSprite) return false;
            *ppName = *(Il2CppString**)((uintptr_t)pSprite + s_off_spd_name);
            *pX = *(int32_t*)((uintptr_t)pSprite + s_off_spd_x);
            *pY = *(int32_t*)((uintptr_t)pSprite + s_off_spd_y);
            *pW = *(int32_t*)((uintptr_t)pSprite + s_off_spd_w);
            *pH = *(int32_t*)((uintptr_t)pSprite + s_off_spd_h);
            *pBL = *(int32_t*)((uintptr_t)pSprite + s_off_spd_bl);
            *pBR = *(int32_t*)((uintptr_t)pSprite + s_off_spd_br);
            *pBT = *(int32_t*)((uintptr_t)pSprite + s_off_spd_bt);
            *pBB = *(int32_t*)((uintptr_t)pSprite + s_off_spd_bb);
            *pPL = *(int32_t*)((uintptr_t)pSprite + s_off_spd_pl);
            *pPR = *(int32_t*)((uintptr_t)pSprite + s_off_spd_pr);
            *pPT = *(int32_t*)((uintptr_t)pSprite + s_off_spd_pt);
            *pPB = *(int32_t*)((uintptr_t)pSprite + s_off_spd_pb);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void SafeWriteSpriteItemRect(void* pSprite, int32_t x, int32_t y, int32_t w, int32_t h) {
        __try {
            if (!pSprite) return;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_x) = x;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_y) = y;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_w) = w;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_h) = h;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeWriteSpriteItemBorders(void* pSprite, int32_t bl, int32_t br, int32_t bt, int32_t bb) {
        __try {
            if (!pSprite) return;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_bl) = bl;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_br) = br;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_bt) = bt;
            *(int32_t*)((uintptr_t)pSprite + s_off_spd_bb) = bb;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallMarkSpriteListChanged(MarkSpriteListAsChangedFn fn, void* atlas) {
        __try {
            if (fn && atlas) fn(atlas, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallAtlasMarkAsChanged(UIAtlasMarkAsChangedFn fn, void* atlas) {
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

    static void BackgroundDumpWorker() {
        while (true) {
            Sleep(500);
            std::vector<PendingDump> toWrite;
            {
                std::lock_guard<std::mutex> lock(g_dumpQueueMutex);
                if (!g_dumpQueue.empty()) {
                    toWrite.swap(g_dumpQueue);
                }
            }
            for (const auto& item : toWrite) {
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
    }

    static void QueueDumpFile(const std::string& path, std::vector<uint8_t>&& data) {
        std::lock_guard<std::mutex> lock(g_dumpQueueMutex);
        g_dumpQueue.push_back({ path, std::move(data) });
    }

    bool Init() {
        Reload();

        if (!g_dumpWorkerStarted.exchange(true)) {
            std::thread(BackgroundDumpWorker).detach();
        }
        return true;
    }

    static void ScanDirectoryForFiles(const std::string& dir,
                                      std::unordered_map<std::string, std::string>& pngMap,
                                      std::unordered_map<std::string, std::string>* pJsonMap = nullptr) {
        std::string search = dir + "/*";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(search.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            std::string fullPath = dir + "/" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ScanDirectoryForFiles(fullPath, pngMap, pJsonMap);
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

    void Reload() {
        std::unique_lock<std::shared_mutex> lock(g_textureMutex);
        g_atlasReplacementPngs.clear();
        g_atlasReplacementJsons.clear();
        g_texture2dReplacementPngs.clear();
        g_legacyReplacementPngs.clear();
        g_legacyReplacementJsons.clear();

        std::string modDir = Config::GetModDirectory();
        std::string transDir = ResolveSubdir(modDir, "translations", { "translations", "Translations" });
        std::string texDir = ResolveSubdir(transDir, "textures", { "textures", "Textures" });

        // 1. Scan translations/textures/Atlas/
        std::string atlasDir = ResolveSubdir(texDir, "Atlas", { "Atlas", "atlas" });
        ScanDirectoryForFiles(atlasDir, g_atlasReplacementPngs, &g_atlasReplacementJsons);

        // 2. Scan translations/textures/Texture2D/
        std::string tex2dDir = ResolveSubdir(texDir, "Texture2D", { "Texture2D", "texture2d", "Texture2d", "textures2d" });
        ScanDirectoryForFiles(tex2dDir, g_texture2dReplacementPngs, nullptr);

        // 3. Scan translations/textures/ root (legacy fallback)
        ScanDirectoryForFiles(texDir, g_legacyReplacementPngs, &g_legacyReplacementJsons);

        char buf[256];
        snprintf(buf, sizeof(buf), "[Texture] Scanned replacements: %zu Atlas PNGs, %zu Atlas JSONs, %zu Texture2D PNGs, %zu Legacy files.",
            g_atlasReplacementPngs.size(), g_atlasReplacementJsons.size(), g_texture2dReplacementPngs.size(),
            g_legacyReplacementPngs.size() + g_legacyReplacementJsons.size());
        Logger::Log(buf);

        TextureHook::ClearCache();
    }

    bool HasReplacement(const std::string& name, bool isAtlas) {
        if (name.empty()) return false;

        auto checkInMemory = [&]() -> bool {
            std::shared_lock<std::shared_mutex> lock(g_textureMutex);
            if (isAtlas) {
                if (g_atlasReplacementPngs.find(name) != g_atlasReplacementPngs.end()) return true;
                if (g_atlasReplacementJsons.find(name) != g_atlasReplacementJsons.end()) return true;
                if (g_legacyReplacementPngs.find(name) != g_legacyReplacementPngs.end()) return true;
                if (g_legacyReplacementJsons.find(name) != g_legacyReplacementJsons.end()) return true;
                return false;
            } else {
                if (g_texture2dReplacementPngs.find(name) != g_texture2dReplacementPngs.end()) return true;
                if (g_legacyReplacementPngs.find(name) != g_legacyReplacementPngs.end()) return true;
                return false;
            }
        };

        if (checkInMemory()) return true;

        static std::atomic<int> s_retryCount{0};
        if (s_retryCount.fetch_add(1) < 3) {
            bool empty = false;
            {
                std::shared_lock<std::shared_mutex> lock(g_textureMutex);
                empty = g_atlasReplacementPngs.empty() && g_texture2dReplacementPngs.empty();
            }
            if (empty) {
                Logger::Log("[Texture] Replacements empty, attempting reload (permission might be newly granted)...");
                Reload();
                if (checkInMemory()) return true;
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

        // Pin custom texture permanently in memory
        Il2Cpp::il2cpp_gchandle_new(texObj, true);

        char okBuf[256];
        snprintf(okBuf, sizeof(okBuf), "[Texture] Successfully loaded custom Texture2D '%s' (%zu bytes) from disk!", name.c_str(), size);
        Logger::Log(okBuf);
        return texObj;
    }

    void* GetReplacementTexture(const std::string& name, bool isAtlas) {
        if (name.empty()) return nullptr;

        std::string filePath;
        {
            std::shared_lock<std::shared_mutex> lock(g_textureMutex);
            if (isAtlas) {
                auto it = g_atlasReplacementPngs.find(name);
                if (it != g_atlasReplacementPngs.end()) {
                    filePath = it->second;
                } else {
                    auto itLeg = g_legacyReplacementPngs.find(name);
                    if (itLeg != g_legacyReplacementPngs.end()) {
                        filePath = itLeg->second;
                    }
                }
            } else {
                auto it = g_texture2dReplacementPngs.find(name);
                if (it != g_texture2dReplacementPngs.end()) {
                    filePath = it->second;
                } else {
                    auto itLeg = g_legacyReplacementPngs.find(name);
                    if (itLeg != g_legacyReplacementPngs.end()) {
                        filePath = itLeg->second;
                    }
                }
            }

            if (filePath.empty()) return nullptr;

            auto itCached = g_cachedTexturesByPath.find(filePath);
            if (itCached != g_cachedTexturesByPath.end()) {
                if (IsObjectAlive(itCached->second)) {
                    return itCached->second;
                }
            }
        }

        void* newTex = CreateTextureFromPngFile(name, filePath);
        if (!newTex) return nullptr;

        {
            std::unique_lock<std::shared_mutex> lock(g_textureMutex);
            g_cachedTexturesByPath[filePath] = newTex;
        }
        return newTex;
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

    void DumpTexture(void* pTexture, const std::string& name, bool isAtlas) {
        if (!pTexture || name.empty()) return;

        if (!isAtlas && IsAtlas(name, pTexture)) {
            return; // Guard: never dump an Atlas into Texture2D
        }

        if (HasReplacement(name, isAtlas)) {
            return; // Already has a translation replacement
        }

        std::string outDir;
        if (isAtlas) {
            outDir = GetDumpedTextureAtlasDir();
        } else {
            std::string cat = GetTextureCategory(name);
            outDir = GetDumpedTexture2DDir() + "/" + cat;
        }
        std::string targetPath = outDir + "/" + name + ".png";

        DWORD attr = GetFileAttributesA(targetPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            if (isAtlas) g_dumpedAtlasTextures.insert(name);
            else g_dumpedTexture2DTextures.insert(name);
            return; // Already dumped to disk
        }

        {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            auto& setRef = isAtlas ? g_dumpedAtlasTextures : g_dumpedTexture2DTextures;
            if (setRef.find(name) != setRef.end()) {
                return;
            }
            setRef.insert(name);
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
            uintptr_t len = *(uintptr_t*)((char*)pngArray + 24);
            if (len > 0) {
                uint8_t* pData = (uint8_t*)pngArray + 32;
                std::vector<uint8_t> bytes(pData, pData + len);
                QueueDumpFile(targetPath, std::move(bytes));

                char buf[256];
                snprintf(buf, sizeof(buf), "[Texture] Dumped %s '%s' (%zu bytes) to disk.",
                    isAtlas ? "Atlas" : "Texture2D", name.c_str(), len);
                Logger::Log(buf);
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
            void* pSprite = pElements[i];
            if (!pSprite) continue;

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

        if (HasReplacement(atlasName, true /* isAtlas */)) {
            return true;
        }

        std::string outDir = GetDumpedTextureAtlasDir();
        std::string jsonPath = outDir + "/" + atlasName + ".json";

        DWORD attr = GetFileAttributesA(jsonPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            g_dumpedAtlasJsons.insert(atlasName);
            return true; // Already dumped to disk
        }

        {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            if (g_dumpedAtlasJsons.find(atlasName) != g_dumpedAtlasJsons.end()) {
                return true; // Already dumped
            }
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

        {
            std::lock_guard<std::mutex> lock(g_dumpStateMutex);
            g_dumpedAtlasJsons.insert(atlasName);
        }

        char buf[256];
        snprintf(buf, sizeof(buf), "[Texture] Successfully dumped atlas JSON '%s' (%zu sprites) to disk.", atlasName.c_str(), sprites.size());
        Logger::Log(buf);
        return true;
    }

    void ApplyAtlasOverrides(void* pAtlas, const std::string& atlasName) {
        if (!pAtlas || atlasName.empty()) return;

        std::string jsonPath;
        {
            std::shared_lock<std::shared_mutex> lock(g_textureMutex);
            auto it = g_atlasReplacementJsons.find(atlasName);
            if (it != g_atlasReplacementJsons.end()) {
                jsonPath = it->second;
            } else {
                auto itLeg = g_legacyReplacementJsons.find(atlasName);
                if (itLeg != g_legacyReplacementJsons.end()) {
                    jsonPath = itLeg->second;
                }
            }
        }
        if (jsonPath.empty()) return;

        std::ifstream file(jsonPath);
        if (!file.is_open()) return;

        std::stringstream ss;
        ss << file.rdbuf();
        std::string content = ss.str();

        ResolveUnityMethods();

        void** pElements = nullptr;
        int32_t size = 0;
        if (!SafeGetSpriteListHeader(pAtlas, &pElements, &size) || !pElements || size <= 0) {
            return;
        }

        bool modified = false;

        for (int32_t i = 0; i < size; ++i) {
            void* pSprite = pElements[i];
            if (!pSprite) continue;

            Il2CppString* sName = nullptr;
            int32_t curX = 0, curY = 0, curW = 0, curH = 0, bl = 0, br = 0, bt = 0, bb = 0;
            int32_t pl = 0, pr = 0, pt = 0, pb = 0;
            if (!SafeReadSpriteItem(pSprite, &sName, &curX, &curY, &curW, &curH, &bl, &br, &bt, &bb, &pl, &pr, &pt, &pb)) continue;

            std::string spName = sName ? Il2CppUtils::Il2CppStringToUtf8(sName) : "";
            if (spName.empty()) continue;

            size_t pos = content.find("\"" + spName + "\"");
            if (pos == std::string::npos) continue;

            size_t braceStart = content.rfind('{', pos);
            size_t braceEnd = content.find('}', pos);
            if (braceStart == std::string::npos || braceEnd == std::string::npos) continue;

            std::string block = content.substr(braceStart, braceEnd - braceStart + 1);

            auto readInt = [&](const std::string& key, int32_t& outVal) {
                size_t kpos = block.find("\"" + key + "\"");
                if (kpos != std::string::npos) {
                    size_t colon = block.find(':', kpos);
                    if (colon != std::string::npos) {
                        try {
                            outVal = std::stoi(block.substr(colon + 1));
                            return true;
                        } catch (...) {}
                    }
                }
                return false;
            };

            int32_t newX = curX, newY = curY, newW = curW, newH = curH;
            readInt("x", newX);
            readInt("y", newY);
            readInt("width", newW);
            readInt("height", newH);

            if (newX != curX || newY != curY || newW != curW || newH != curH) {
                SafeWriteSpriteItemRect(pSprite, newX, newY, newW, newH);
                modified = true;
            }

            int32_t newBL = bl, newBR = br, newBT = bt, newBB = bb;
            bool bBorderChanged = false;
            if (readInt("borderLeft", newBL)) bBorderChanged = true;
            if (readInt("borderRight", newBR)) bBorderChanged = true;
            if (readInt("borderTop", newBT)) bBorderChanged = true;
            if (readInt("borderBottom", newBB)) bBorderChanged = true;

            if (bBorderChanged) {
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
