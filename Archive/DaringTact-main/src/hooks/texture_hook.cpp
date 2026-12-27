#include "texture_hook.h"
#include "hook/detour.h"
#include "logger.h"
#include "config.h"
#include "translation/texture_mgr.h"
#include "il2cpp/il2cpp_utils.h"
#include "platform.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <shared_mutex>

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
        TextureManager::ObjectIdentity identity;
        std::string manifestName;
        std::string atlasName;
        std::string texName;
        bool hasReplacement = false;
        bool dumped = false;
    };
    static std::mutex s_atlasCacheMutex;
    static std::unordered_map<void*, AtlasEntry> s_atlasCache;

    static std::shared_mutex s_unreplacedMutex;
    static std::unordered_map<void*, TextureManager::ObjectIdentity> s_unreplacedTextures;

    void ClearCache() {
        {
            std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
            s_atlasCache.clear();
        }
        {
            std::unique_lock<std::shared_mutex> lock(s_unreplacedMutex);
            s_unreplacedTextures.clear();
        }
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
            __try {
                void* m = pAtlasGetMaterial(atlas, nullptr);
                if (m) return m;
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        size_t offset = (s_offset_UIAtlas_mMaterial != 0) ? s_offset_UIAtlas_mMaterial : 0x20;
        void* outMat = nullptr;
        return SafeReadPtr((const void*)((uintptr_t)atlas + offset), &outMat) ? outMat : nullptr;
    }

    static void* SafeGetSpriteAtlas(void* sprite) {
        if (!sprite) return nullptr;
        if (pUISpriteGetAtlas) {
            __try {
                void* a = pUISpriteGetAtlas(sprite, nullptr);
                if (a) return a;
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        size_t offset = (s_offset_UISprite_mAtlas != 0) ? s_offset_UISprite_mAtlas : 0x1D0;
        void* outAtlas = nullptr;
        return SafeReadPtr((const void*)((uintptr_t)sprite + offset), &outAtlas) ? outAtlas : nullptr;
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

        TextureManager::ObjectIdentity atlasId = TextureManager::GetObjectIdentity(pAtlas);
        if (!atlasId.IsValid()) return;

        // Fast path: check if atlas is already inspected (and verify pointer has not been recycled)
        {
            std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
            auto it = s_atlasCache.find(pAtlas);
            if (it != s_atlasCache.end()) {
                if (!it->second.identity.Matches(atlasId)) {
                    s_atlasCache.erase(it);
                } else if (!it->second.hasReplacement && (!Config::Current.dump_textures || it->second.dumped)) {
                    return; // Negative hit: already known to have no replacement!
                }
            }
        }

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

        if (curTex && TextureManager::IsReplacementTexture(curTex)) {
            return;
        }

        std::string texName = curTex ? GetUnityObjectName(curTex) : "";
        std::string atlasName = GetUnityObjectName(pAtlas);
        CleanName(texName);
        CleanName(atlasName);

        void* assetRef = curTex ? curTex : pAtlas;
        if (curTex) {
            std::string texRawBdl, atlasRawBdl;
            uint32_t texCrc = 0, atlasCrc = 0;
            bool texCustom = false, atlasCustom = false;
            std::string curTexScope = TextureManager::GetAssetBundleInfo(curTex, &texRawBdl, &texCrc, &texCustom);
            std::string pAtlasScope = TextureManager::GetAssetBundleInfo(pAtlas, &atlasRawBdl, &atlasCrc, &atlasCustom);

            auto isNonHashed = [](const std::string& scope) {
                return !scope.empty() && scope.length() != 40;
            };

            // Never clobber an already-registered origin with a weaker fallback guess.
            // Prefer curTex's origin for shared/variant atlases (e.g. AtlasQuestMapBase_Additive).
            if (isNonHashed(curTexScope) && (texCrc != 0 || !isNonHashed(pAtlasScope) || atlasCrc == 0)) {
                if (pAtlasScope.empty()) {
                    TextureManager::InheritOrigin(curTex, pAtlas);
                } else if (texCrc != 0 && atlasCrc == 0) {
                    TextureManager::RegisterAssetOrigin(pAtlas, !texRawBdl.empty() ? texRawBdl : curTexScope, texCrc, texCustom);
                }
            } else if (isNonHashed(pAtlasScope) && (atlasCrc != 0 || !isNonHashed(curTexScope))) {
                if (curTexScope.empty()) {
                    TextureManager::InheritOrigin(pAtlas, curTex);
                } else if (atlasCrc != 0 && texCrc == 0) {
                    TextureManager::RegisterAssetOrigin(curTex, !atlasRawBdl.empty() ? atlasRawBdl : pAtlasScope, atlasCrc, atlasCustom);
                }
            } else {
                std::string deducedScope;
                if (!texName.empty()) {
                    deducedScope = TextureManager::DeduceAssetBundleInfo(curTex, texName, &texRawBdl, &texCrc, &texCustom);
                }
                if (!deducedScope.empty()) {
                    TextureManager::InheritOrigin(curTex, pAtlas);
                } else {
                    std::string pAtlasDeduced = TextureManager::DeduceAssetBundleInfo(pAtlas, atlasName, &atlasRawBdl, &atlasCrc, &atlasCustom);
                    if (!pAtlasDeduced.empty()) {
                        TextureManager::InheritOrigin(pAtlas, curTex);
                    }
                }
            }
        }

        AtlasEntry entry;
        bool haveEntry = false;
        {
            std::lock_guard<std::mutex> lock(s_atlasCacheMutex);
            auto it = s_atlasCache.find(pAtlas);
            if (it != s_atlasCache.end() && it->second.identity.Matches(atlasId)) {
                entry = it->second;
                haveEntry = true;
            }
        }

        if (!haveEntry) {
            std::string manifestName = !texName.empty() ? texName : atlasName;
            if (manifestName.empty()) return;

            TextureManager::RegisterAtlas(manifestName, curTex);
            if (!texName.empty()) TextureManager::RegisterAtlas(texName, curTex);
            if (!atlasName.empty()) TextureManager::RegisterAtlas(atlasName, curTex);

            bool hasRep = TextureManager::HasReplacement(manifestName, true, assetRef) ||
                          (!texName.empty() && TextureManager::HasReplacement(texName, true, assetRef)) ||
                          (!atlasName.empty() && TextureManager::HasReplacement(atlasName, true, assetRef));

            entry.identity = atlasId;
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
                repTex = TextureManager::GetReplacementTexture(entry.texName, true, assetRef);
            }
            if (!repTex && !entry.atlasName.empty()) {
                repTex = TextureManager::GetReplacementTexture(entry.atlasName, true, assetRef);
            }
            if (!repTex && !entry.manifestName.empty()) {
                repTex = TextureManager::GetReplacementTexture(entry.manifestName, true, assetRef);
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
                auto it = s_atlasCache.find(pAtlas);
                if (it != s_atlasCache.end() && it->second.identity.Matches(atlasId)) {
                    it->second.dumped = true;
                }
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
        if (TextureManager::IsReplacementTexture(tex)) return tex;

        TextureManager::ObjectIdentity texId = TextureManager::GetObjectIdentity(tex);
        if (!texId.IsValid()) return tex;

        {
            std::shared_lock<std::shared_mutex> lock(s_unreplacedMutex);
            auto it = s_unreplacedTextures.find(tex);
            if (it != s_unreplacedTextures.end() && it->second.Matches(texId)) {
                return tex; // Fast path: verified unreplaced
            }
        }

        std::string texName = GetUnityObjectName(tex);
        if (texName.empty()) return tex;
        CleanName(texName);

        if (TextureManager::IsAtlas(texName, tex)) {
            if (Config::Current.enable_texture_replacement) {
                void* repTex = TextureManager::GetReplacementTexture(texName, true, tex);
                if (repTex) return repTex;
            }
            {
                std::unique_lock<std::shared_mutex> lock(s_unreplacedMutex);
                s_unreplacedTextures[tex] = texId;
            }
            return tex;
        }

        if (Config::Current.enable_texture_replacement) {
            void* repTex = TextureManager::GetReplacementTexture(texName, false, tex);
            if (repTex) {
                return repTex;
            }
        }

        if (Config::Current.dump_textures && !TextureManager::HasReplacement(texName, false, tex)) {
            TextureManager::DumpTexture(tex, texName, false);
        }

        {
            std::unique_lock<std::shared_mutex> lock(s_unreplacedMutex);
            s_unreplacedTextures[tex] = texId;
        }
        return tex;
    }

    static void Hook_UITexture_set_mainTexture(void* __this, void* texture, const void* method) {
        // Do NOT propagate __this (UITexture widget) bundle origin onto assigned textures:
        // a widget from one bundle often receives runtime-generated or external textures (e.g. MixTexture).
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

    typedef void (*MaterialSetTextureByNameFn)(void* mat, Il2CppString* name, void* value, const void* method);
    typedef void (*MaterialSetTextureByIdFn)(void* mat, int32_t nameID, void* value, const void* method);
    typedef void* (*MaterialGetTextureByNameFn)(void* mat, Il2CppString* name, const void* method);

    static MaterialSetTextureByNameFn o_Material_SetTextureByName = nullptr;
    static MaterialSetTextureByNameFn pMaterialSetTextureByName = nullptr;
    static MaterialSetTextureByIdFn o_Material_SetTextureById = nullptr;
    static MaterialGetTextureByNameFn pMaterialGetTextureByName = nullptr;

    static void* SafeCallMaterialGetTextureByName(MaterialGetTextureByNameFn fn, void* mat, Il2CppString* name) {
        if (!fn || !mat || !name) return nullptr;
        __try {
            return fn(mat, name, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void SafeCallMaterialSetTextureByName(MaterialSetTextureByNameFn fn, void* mat, Il2CppString* name, void* tex, const void* method) {
        if (!fn || !mat || !name) return;
        __try {
            fn(mat, name, tex, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallMaterialSetTextureById(MaterialSetTextureByIdFn fn, void* mat, int32_t nameID, void* tex, const void* method) {
        if (!fn || !mat) return;
        __try {
            fn(mat, nameID, tex, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void* ResolveMaterialTextureReplacement(void* mat, void* texture) {
        if (!texture) return texture;
        if (TextureManager::IsReplacementTexture(texture)) {
            return texture;
        }

        // Do NOT propagate Material bundle origin onto assigned textures (e.g. runtime MixTexture)
        (void)mat;

        if (TextureManager::IsObjectAlive(texture) && (Config::Current.enable_texture_replacement || Config::Current.dump_textures)) {
            std::string texName = GetUnityObjectName(texture);
            if (!texName.empty()) {
                CleanName(texName);
                if (TextureManager::IsAtlas(texName, texture)) {
                    if (Config::Current.enable_texture_replacement) {
                        void* repTex = TextureManager::GetReplacementTexture(texName, true, texture);
                        if (repTex) {
                            return repTex;
                        }
                    }
                } else {
                    bool replaced = false;
                    if (Config::Current.enable_texture_replacement) {
                        void* repTex = TextureManager::GetReplacementTexture(texName, false, texture);
                        if (repTex) {
                            texture = repTex;
                            replaced = true;
                        }
                    }
                    if (!replaced && Config::Current.dump_textures && !TextureManager::HasReplacement(texName, false, texture)) {
                        TextureManager::DumpTexture(texture, texName, false);
                    }
                }
            }
        }
        return texture;
    }

    static void TryReplaceMaterialAlphaTex(void* mat) {
        static thread_local bool s_inAlphaCheck = false;
        if (s_inAlphaCheck || !mat || !Config::Current.enable_texture_replacement) return;
        MaterialSetTextureByNameFn setFn = o_Material_SetTextureByName ? o_Material_SetTextureByName : pMaterialSetTextureByName;
        if (!pMaterialGetTextureByName || !setFn) return;

        s_inAlphaCheck = true;
        Il2CppString* alphaProp = Il2CppUtils::Utf8ToIl2CppString("_AlphaTex");
        if (alphaProp) {
            void* curAlpha = SafeCallMaterialGetTextureByName(pMaterialGetTextureByName, mat, alphaProp);
            if (curAlpha && !TextureManager::IsReplacementTexture(curAlpha)) {
                void* repAlpha = ResolveMaterialTextureReplacement(mat, curAlpha);
                if (repAlpha && repAlpha != curAlpha) {
                    SafeCallMaterialSetTextureByName(setFn, mat, alphaProp, repAlpha, nullptr);
                }
            }
        }
        s_inAlphaCheck = false;
    }

    static void Hook_Material_set_mainTexture(void* __this, void* texture) {
        texture = ResolveMaterialTextureReplacement(__this, texture);

        if (o_Material_set_mainTexture) {
            SafeSetMaterialTexture(o_Material_set_mainTexture, __this, texture);
        }

        TryReplaceMaterialAlphaTex(__this);
    }

    static void Hook_Material_SetTextureByName(void* __this, Il2CppString* name, void* value, const void* method) {
        value = ResolveMaterialTextureReplacement(__this, value);
        if (o_Material_SetTextureByName) {
            SafeCallMaterialSetTextureByName(o_Material_SetTextureByName, __this, name, value, method);
        }
    }

    static void Hook_Material_SetTextureById(void* __this, int32_t nameID, void* value, const void* method) {
        value = ResolveMaterialTextureReplacement(__this, value);
        if (o_Material_SetTextureById) {
            SafeCallMaterialSetTextureById(o_Material_SetTextureById, __this, nameID, value, method);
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

        // 4. Hook Material::set_mainTexture, Material::SetTexture(string/int) & resolve GetTexture(string)
        void* pMatSet = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1);
        if (pMatSet) {
            if (Hook::CreateHook(pMatSet, (void*)Hook_Material_set_mainTexture, (void**)&o_Material_set_mainTexture)) {
                Logger::Log("[Texture] Hooked Material::set_mainTexture.");
            }
        }

        Il2CppClass* matKlass = Il2CppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Material");
        if (matKlass && Il2Cpp::il2cpp_class_get_methods && Il2Cpp::il2cpp_method_get_name && Il2Cpp::il2cpp_method_get_param_count) {
            void* iter = nullptr;
            const MethodInfo* m = nullptr;
            while ((m = Il2Cpp::il2cpp_class_get_methods(matKlass, &iter)) != nullptr) {
                const char* mName = Il2Cpp::il2cpp_method_get_name(m);
                if (!mName) continue;
                uint32_t pCount = Il2Cpp::il2cpp_method_get_param_count(m);
                const char* p0Type = nullptr;
                if (pCount >= 1 && Il2Cpp::il2cpp_method_get_param && Il2Cpp::il2cpp_type_get_name) {
                    const Il2CppType* t0 = Il2Cpp::il2cpp_method_get_param(m, 0);
                    if (t0) p0Type = Il2Cpp::il2cpp_type_get_name(t0);
                }
                const char* p0Name = (pCount >= 1 && Il2Cpp::il2cpp_method_get_param_name)
                    ? Il2Cpp::il2cpp_method_get_param_name(m, 0) : nullptr;
                if (strstr(mName, "Texture")) {
                    char dbg[256];
                    snprintf(dbg, sizeof(dbg), "[Texture] Material method: %s (argc=%u, p0Type=%s, p0Name=%s)",
                             mName, pCount, p0Type ? p0Type : "null", p0Name ? p0Name : "null");
                    Logger::Log(dbg);
                }
                bool isStrParam = (p0Type && (strcmp(p0Type, "System.String") == 0 || strstr(p0Type, "String") != nullptr || strcmp(p0Type, "string") == 0)) ||
                                  (p0Name && (strcmp(p0Name, "name") == 0 || strcmp(p0Name, "propertyName") == 0));
                bool isIntParam = (p0Type && (strcmp(p0Type, "System.Int32") == 0 || strstr(p0Type, "Int32") != nullptr || strcmp(p0Type, "int") == 0)) ||
                                  (p0Name && (strcmp(p0Name, "nameID") == 0 || (strcmp(p0Name, "name") == 0 && !isStrParam)));

                if (strcmp(mName, "GetTexture") == 0 && pCount == 1 && isStrParam && !pMaterialGetTextureByName) {
                    pMaterialGetTextureByName = (MaterialGetTextureByNameFn)Il2Cpp::il2cpp_method_get_pointer(m);
                } else if (strcmp(mName, "SetTexture") == 0 && pCount == 2 && isStrParam && !pMaterialSetTextureByName) {
                    void* addr = Il2Cpp::il2cpp_method_get_pointer(m);
                    pMaterialSetTextureByName = (MaterialSetTextureByNameFn)addr;
                    if (addr && Hook::CreateHook(addr, (void*)Hook_Material_SetTextureByName, (void**)&o_Material_SetTextureByName)) {
                        Logger::Log("[Texture] Hooked Material::SetTexture(string, Texture).");
                    }
                } else if ((strcmp(mName, "SetTexture") == 0 || strcmp(mName, "SetTextureImpl") == 0) &&
                           pCount == 2 && isIntParam && !o_Material_SetTextureById) {
                    void* addr = Il2Cpp::il2cpp_method_get_pointer(m);
                    if (addr && Hook::CreateHook(addr, (void*)Hook_Material_SetTextureById, (void**)&o_Material_SetTextureById)) {
                        char msg[128];
                        snprintf(msg, sizeof(msg), "[Texture] Hooked Material::%s(int, Texture).", mName);
                        Logger::Log(msg);
                    }
                }
            }
        } else {
            Logger::Log("[Texture] Material class or method reflection unavailable for SetTexture hooks.");
        }

        return true;
    }
}
