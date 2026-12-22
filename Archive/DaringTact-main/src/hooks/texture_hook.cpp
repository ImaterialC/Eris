#include "texture_hook.h"
#include "hook/detour.h"
#include "logger.h"
#include "config.h"
#include "translation/texture_mgr.h"
#include "il2cpp/il2cpp_utils.h"
#include "platform.h"
#include <string>
#include <unordered_set>
#include <mutex>

namespace TextureHook {
    typedef void* (*UISpriteGetMaterialFn)(void* __this, const void* method);
    static UISpriteGetMaterialFn o_UISprite_get_material = nullptr;

    typedef void (*UISpriteSetAtlasFn)(void* __this, void* atlas, const void* method);
    static UISpriteSetAtlasFn o_UISprite_set_atlas = nullptr;

    typedef void* (*UIAtlasGetTextureFn)(void* atlas, const void* method);
    static UIAtlasGetTextureFn pAtlasGetTexture = nullptr;

    typedef void (*UITextureSetTextureFn)(void* __this, void* tex, const void* method);
    static UITextureSetTextureFn o_UITexture_set_mainTexture = nullptr;

    typedef void* (*UITextureGetTextureFn)(void* __this, const void* method);
    static UITextureGetTextureFn o_UITexture_get_mainTexture = nullptr;

    typedef void (*MaterialSetTextureFn)(void* __this, void* tex);
    static MaterialSetTextureFn o_Material_set_mainTexture = nullptr;
    static MaterialSetTextureFn pMaterialSetMainTexture = nullptr;

    typedef void* (*MaterialGetTextureFn)(void* __this);
    static MaterialGetTextureFn pMaterialGetMainTexture = nullptr;

    typedef Il2CppString* (*GetObjectNameFn)(void* obj, const void* method);
    static GetObjectNameFn pGetObjectName = nullptr;

    typedef void* (*UISpriteGetAtlasFn)(void* __this, const void* method);
    static UISpriteGetAtlasFn pUISpriteGetAtlas = nullptr;
    static size_t s_offset_UISprite_mAtlas = 0;

    typedef void* (*UIAtlasGetMaterialFn)(void* atlas, const void* method);
    static UIAtlasGetMaterialFn pAtlasGetMaterial = nullptr;
    static size_t s_offset_UIAtlas_mMaterial = 0;

    struct AtlasEntry {
        std::string manifestName;
        std::string atlasName;
        std::string texName;
        bool hasReplacement = false;
        bool dumped = false;
    };
    static std::mutex s_atlasCacheMutex;
    static std::unordered_map<void*, AtlasEntry> s_atlasCache;

    void ClearCache() {
        std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
        s_atlasCache.clear();
    }

    // Pure C SEH helpers (no C++ objects declared in functions with __try)
    static void* SafeCallGetTexture(UIAtlasGetTextureFn fn, void* atlas) {
        __try {
            return fn ? fn(atlas, nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void* SafeCallGetMaterialField(void* atlas) {
        if (!atlas) return nullptr;
        if (pAtlasGetMaterial) {
            void* m = pAtlasGetMaterial(atlas, nullptr);
            if (m) return m;
        }
        if (s_offset_UIAtlas_mMaterial != 0) {
            return *(void**)((uintptr_t)atlas + s_offset_UIAtlas_mMaterial);
        }
        return *(void**)((uintptr_t)atlas + 0x20);
    }

    static void* SafeGetSpriteAtlas(void* sprite) {
        if (!sprite) return nullptr;
        if (pUISpriteGetAtlas) {
            void* a = pUISpriteGetAtlas(sprite, nullptr);
            if (a) return a;
        }
        if (s_offset_UISprite_mAtlas != 0) {
            return *(void**)((uintptr_t)sprite + s_offset_UISprite_mAtlas);
        }
        return *(void**)((uintptr_t)sprite + 0x1D0);
    }

    static void* SafeGetMaterialTexture(MaterialGetTextureFn fn, void* mat) {
        __try {
            return fn ? fn(mat) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void SafeSetMaterialTexture(MaterialSetTextureFn fn, void* mat, void* tex) {
        __try {
            if (fn && mat) fn(mat, tex);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallUITextureSet(UITextureSetTextureFn fn, void* obj, void* tex, const void* method) {
        __try {
            if (fn && obj) fn(obj, tex, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void* SafeCallUITextureGet(UITextureGetTextureFn fn, void* obj, const void* method) {
        __try {
            return fn ? fn(obj, method) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppString* SafeCallGetObjectName(GetObjectNameFn fn, void* obj) {
        __try {
            return fn ? fn(obj, nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void CleanName(std::string& name) {
        size_t pos = name.rfind("(Clone)");
        if (pos != std::string::npos) {
            name = name.substr(0, pos);
        }
    }

    static std::string GetUnityObjectName(void* obj) {
        if (!obj) return "";
        if (!pGetObjectName) {
            pGetObjectName = (GetObjectNameFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0);
        }
        if (!pGetObjectName) return "";

        Il2CppString* s = SafeCallGetObjectName(pGetObjectName, obj);
        return s ? Il2CppUtils::Il2CppStringToUtf8(s) : "";
    }

    static void ProcessAtlas(void* pAtlas, void* pHintMat = nullptr) {
        if (!pAtlas) return;

        static thread_local bool s_inProcessAtlas = false;
        if (s_inProcessAtlas) return;
        struct ScopeGuard {
            bool& b;
            ScopeGuard(bool& val) : b(val) { b = true; }
            ~ScopeGuard() { b = false; }
        } guard(s_inProcessAtlas);

        void* pMat = pHintMat ? pHintMat : SafeCallGetMaterialField(pAtlas);
        void* curTex = nullptr;

        if (pAtlasGetTexture) {
            curTex = SafeCallGetTexture(pAtlasGetTexture, pAtlas);
        }
        if (!curTex && pMat && pMaterialGetMainTexture) {
            curTex = SafeGetMaterialTexture(pMaterialGetMainTexture, pMat);
        }

        AtlasEntry entry;
        bool haveEntry = false;
        {
            std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
            auto it = s_atlasCache.find(pAtlas);
            if (it != s_atlasCache.end()) {
                entry = it->second;
                haveEntry = true;
            }
        }

        if (!haveEntry) {
            std::string texName = curTex ? GetUnityObjectName(curTex) : "";
            std::string atlasName = GetUnityObjectName(pAtlas);
            CleanName(texName);
            CleanName(atlasName);

            std::string manifestName = !texName.empty() ? texName : atlasName;
            if (manifestName.empty()) return;

            TextureManager::RegisterAtlas(manifestName, curTex);
            if (!texName.empty()) TextureManager::RegisterAtlas(texName, curTex);
            if (!atlasName.empty()) TextureManager::RegisterAtlas(atlasName, curTex);

            bool hasRep = TextureManager::HasReplacement(manifestName, true) ||
                          (!texName.empty() && TextureManager::HasReplacement(texName, true)) ||
                          (!atlasName.empty() && TextureManager::HasReplacement(atlasName, true));

            entry.manifestName = manifestName;
            entry.atlasName = atlasName;
            entry.texName = texName;
            entry.hasReplacement = hasRep;
            entry.dumped = false;

            std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
            s_atlasCache[pAtlas] = entry;
        }

        // 1. Replace atlas texture if replacement exists
        if (Config::Current.enable_texture_replacement && entry.hasReplacement) {
            void* repTex = nullptr;
            if (!entry.texName.empty()) {
                repTex = TextureManager::GetReplacementTexture(entry.texName, true);
            }
            if (!repTex && !entry.atlasName.empty()) {
                repTex = TextureManager::GetReplacementTexture(entry.atlasName, true);
            }
            if (!repTex && !entry.manifestName.empty()) {
                repTex = TextureManager::GetReplacementTexture(entry.manifestName, true);
            }

            if (repTex && repTex != curTex && pMat) {
                MaterialSetTextureFn setFn = o_Material_set_mainTexture ? o_Material_set_mainTexture : pMaterialSetMainTexture;
                if (setFn) {
                    SafeSetMaterialTexture(setFn, pMat, repTex);
                }

                TextureManager::ApplyAtlasOverrides(pAtlas, entry.manifestName);
                if (!entry.atlasName.empty() && entry.atlasName != entry.manifestName) {
                    TextureManager::ApplyAtlasOverrides(pAtlas, entry.atlasName);
                }

                char buf[256];
                snprintf(buf, sizeof(buf), "[Texture] Replaced atlas texture for '%s' (Texture: '%s').", entry.atlasName.c_str(), entry.texName.c_str());
                Logger::Log(buf);
            }
            return;
        }

        // 2. Dump atlas texture and sprite JSON data ONLY if NOT replaced
        if (Config::Current.dump_textures && !entry.dumped && !entry.hasReplacement) {
            if (curTex) {
                TextureManager::DumpTexture(curTex, entry.manifestName, true);
            }
            bool dumpedAtlas = TextureManager::DumpAtlasData(pAtlas, entry.manifestName);
            if (!entry.atlasName.empty() && entry.atlasName != entry.manifestName) {
                TextureManager::DumpAtlasData(pAtlas, entry.atlasName);
            }
            if (dumpedAtlas) {
                std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
                s_atlasCache[pAtlas].dumped = true;
            }
        }
    }

    static void Hook_UISprite_set_atlas(void* __this, void* atlas, const void* method) {
        if (atlas && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            ProcessAtlas(atlas);
        }
        if (o_UISprite_set_atlas) {
            o_UISprite_set_atlas(__this, atlas, method);
        }
    }

    static void* Hook_UISprite_get_material(void* __this, const void* method) {
        void* mat = o_UISprite_get_material ? o_UISprite_get_material(__this, method) : nullptr;
        if (__this && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            void* atlas = SafeGetSpriteAtlas(__this);
            if (atlas) {
                ProcessAtlas(atlas, mat);
            }
        }
        return mat;
    }

    static void* ProcessTextureWidget(void* __this, void* tex) {
        if (!tex) return tex;
        if (!TextureManager::IsObjectAlive(tex)) return tex;

        std::string texName = GetUnityObjectName(tex);
        if (texName.empty()) return tex;
        CleanName(texName);

        if (TextureManager::IsAtlas(texName, tex)) {
            if (Config::Current.enable_texture_replacement) {
                void* repTex = TextureManager::GetReplacementTexture(texName, true);
                if (repTex) return repTex;
            }
            return tex;
        }

        if (Config::Current.enable_texture_replacement) {
            void* repTex = TextureManager::GetReplacementTexture(texName, false);
            if (repTex) {
                return repTex;
            }
        }

        if (Config::Current.dump_textures && !TextureManager::HasReplacement(texName, false)) {
            TextureManager::DumpTexture(tex, texName, false);
        }

        return tex;
    }

    static void Hook_UITexture_set_mainTexture(void* __this, void* texture, const void* method) {
        if (texture && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            texture = ProcessTextureWidget(__this, texture);
        }

        if (o_UITexture_set_mainTexture) {
            SafeCallUITextureSet(o_UITexture_set_mainTexture, __this, texture, method);
        }
    }

    static void* Hook_UITexture_get_mainTexture(void* __this, const void* method) {
        void* tex = nullptr;
        if (o_UITexture_get_mainTexture) {
            tex = SafeCallUITextureGet(o_UITexture_get_mainTexture, __this, method);
        }

        if (tex && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            tex = ProcessTextureWidget(__this, tex);
        }
        return tex;
    }

    static void Hook_Material_set_mainTexture(void* __this, void* texture) {
        if (texture && TextureManager::IsObjectAlive(texture) && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            std::string texName = GetUnityObjectName(texture);
            if (!texName.empty()) {
                CleanName(texName);
                if (TextureManager::IsAtlas(texName, texture)) {
                    if (Config::Current.enable_texture_replacement) {
                        void* repTex = TextureManager::GetReplacementTexture(texName, true);
                        if (repTex) {
                            texture = repTex;
                        }
                    }
                } else {
                    bool replaced = false;
                    if (Config::Current.enable_texture_replacement) {
                        void* repTex = TextureManager::GetReplacementTexture(texName, false);
                        if (repTex) {
                            texture = repTex;
                            replaced = true;
                        }
                    }
                    if (!replaced && Config::Current.dump_textures && !TextureManager::HasReplacement(texName, false)) {
                        TextureManager::DumpTexture(texture, texName, false);
                    }
                }
            }
        }

        if (o_Material_set_mainTexture) {
            SafeSetMaterialTexture(o_Material_set_mainTexture, __this, texture);
        }
    }

    bool Install() {
        TextureManager::Init();

        pMaterialGetMainTexture = (MaterialGetTextureFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "get_mainTexture", 0);
        pMaterialSetMainTexture = (MaterialSetTextureFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1);
        pGetObjectName = (GetObjectNameFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0);
        pAtlasGetTexture = (UIAtlasGetTextureFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_texture", 0);

        pUISpriteGetAtlas = (UISpriteGetAtlasFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_atlas", 0);
        pAtlasGetMaterial = (UIAtlasGetMaterialFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_spriteMaterial", 0);
        if (!pAtlasGetMaterial) {
            pAtlasGetMaterial = (UIAtlasGetMaterialFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_material", 0);
        }

        Il2CppClass* spriteKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "UISprite");
        if (spriteKlass && Il2Cpp::il2cpp_class_get_field_from_name) {
            FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(spriteKlass, "mAtlas");
            if (!f) f = Il2Cpp::il2cpp_class_get_field_from_name(spriteKlass, "atlas");
            if (f && Il2Cpp::il2cpp_field_get_offset) {
                s_offset_UISprite_mAtlas = Il2Cpp::il2cpp_field_get_offset(f);
                char logBuf[128];
                snprintf(logBuf, sizeof(logBuf), "[Texture] Resolved UISprite::mAtlas offset: 0x%zx", s_offset_UISprite_mAtlas);
                Logger::Log(logBuf);
            }
        }

        Il2CppClass* atlasKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "", "UIAtlas");
        if (atlasKlass && Il2Cpp::il2cpp_class_get_field_from_name) {
            FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(atlasKlass, "material");
            if (!f) f = Il2Cpp::il2cpp_class_get_field_from_name(atlasKlass, "mMaterial");
            if (f && Il2Cpp::il2cpp_field_get_offset) {
                s_offset_UIAtlas_mMaterial = Il2Cpp::il2cpp_field_get_offset(f);
                char logBuf[128];
                snprintf(logBuf, sizeof(logBuf), "[Texture] Resolved UIAtlas::material offset: 0x%zx", s_offset_UIAtlas_mMaterial);
                Logger::Log(logBuf);
            }
        }

        // 1. Hook UISprite::set_atlas
        void* pSetAtlas = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "set_atlas", 1);
        if (pSetAtlas) {
            if (Hook::CreateHook(pSetAtlas, (void*)Hook_UISprite_set_atlas, (void**)&o_UISprite_set_atlas)) {
                Logger::Log("[Texture] Hooked UISprite::set_atlas.");
            }
        }

        // 2. Hook UISprite::get_material
        void* pSpriteGetMat = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_material", 0);
        if (pSpriteGetMat) {
            if (Hook::CreateHook(pSpriteGetMat, (void*)Hook_UISprite_get_material, (void**)&o_UISprite_get_material)) {
                Logger::Log("[Texture] Hooked UISprite::get_material.");
            }
        }

        // 3. Hook UITexture::set_mainTexture & get_mainTexture
        void* pUITexSet = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "set_mainTexture", 1);
        if (pUITexSet) {
            if (Hook::CreateHook(pUITexSet, (void*)Hook_UITexture_set_mainTexture, (void**)&o_UITexture_set_mainTexture)) {
                Logger::Log("[Texture] Hooked UITexture::set_mainTexture.");
            }
        }

        void* pUITexGet = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "get_mainTexture", 0);
        if (pUITexGet) {
            if (Hook::CreateHook(pUITexGet, (void*)Hook_UITexture_get_mainTexture, (void**)&o_UITexture_get_mainTexture)) {
                Logger::Log("[Texture] Hooked UITexture::get_mainTexture.");
            }
        }

        // 4. Hook Material::set_mainTexture
        void* pMatSet = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1);
        if (pMatSet) {
            if (Hook::CreateHook(pMatSet, (void*)Hook_Material_set_mainTexture, (void**)&o_Material_set_mainTexture)) {
                Logger::Log("[Texture] Hooked Material::set_mainTexture.");
            }
        }

        return true;
    }
}
