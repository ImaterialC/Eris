#include "hooks/texture_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "hook/hook_engine.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include "unity/texture_manager.h"

#include <mutex>
#include <string>
#include <unordered_map>

namespace eris::hooks::texture {

namespace {

using namespace il2cpp;

using UISpriteGetMaterialFn = void* (*)(void* self, const void* method);
using UISpriteSetAtlasFn = void (*)(void* self, void* atlas, const void* method);
using UISpriteGetAtlasFn = void* (*)(void* self, const void* method);
using UIAtlasGetTextureFn = void* (*)(void* atlas, const void* method);
using UIAtlasGetMaterialFn = void* (*)(void* atlas, const void* method);
using UITextureSetTextureFn = void (*)(void* self, void* tex, const void* method);
using UITextureGetTextureFn = void* (*)(void* self, const void* method);
using MaterialSetTextureFn = void (*)(void* self, void* tex, const void* method);
using MaterialGetTextureFn = void* (*)(void* self, const void* method);
using GetObjectNameFn = Il2CppString* (*)(void* obj, const void* method);

UISpriteGetMaterialFn o_UISprite_get_material = nullptr;
UISpriteSetAtlasFn o_UISprite_set_atlas = nullptr;
UISpriteGetAtlasFn p_UISprite_get_atlas = nullptr;
UIAtlasGetTextureFn p_Atlas_get_texture = nullptr;
UIAtlasGetMaterialFn p_Atlas_get_material = nullptr;
UITextureSetTextureFn o_UITexture_set_mainTexture = nullptr;
UITextureGetTextureFn o_UITexture_get_mainTexture = nullptr;
MaterialSetTextureFn o_Material_set_mainTexture = nullptr;
MaterialSetTextureFn p_Material_set_mainTexture = nullptr;
MaterialGetTextureFn p_Material_get_mainTexture = nullptr;
GetObjectNameFn p_Object_get_name = nullptr;

struct AtlasCacheEntry {
    std::string manifestName;
    std::string atlasName;
    std::string texName;
    bool hasReplacement = false;
};

std::mutex g_cacheMutex;
std::unordered_map<void*, AtlasCacheEntry> g_atlasCache;
thread_local bool t_inProcessAtlas = false;

std::string CleanName(std::string name) {
    const size_t pos = name.rfind("(Clone)");
    if (pos != std::string::npos) {
        name.erase(pos);
    }
    return name;
}

std::string GetObjectName(void* obj) {
    if (!obj || !p_Object_get_name || !metadata::IsUnityObjectAlive(obj)) return "";
    return api::StringToUtf8(p_Object_get_name(obj, nullptr));
}

void* GetAtlasMaterial(void* atlas) {
    if (!atlas) return nullptr;
    if (p_Atlas_get_material) {
        if (void* m = p_Atlas_get_material(atlas, nullptr)) return m;
    }
    const auto& L = metadata::Layout();
    return L.uiAtlas_material ? *L.uiAtlas_material.Ptr<void*>(atlas) : nullptr;
}

void* GetSpriteAtlas(void* sprite) {
    if (!sprite) return nullptr;
    if (p_UISprite_get_atlas) {
        if (void* a = p_UISprite_get_atlas(sprite, nullptr)) return a;
    }
    const auto& L = metadata::Layout();
    return L.uiSprite_atlas ? *L.uiSprite_atlas.Ptr<void*>(sprite) : nullptr;
}

void ProcessAtlas(void* atlas, void* hintMat = nullptr) {
    if (!atlas || t_inProcessAtlas || !config::Snapshot().enable_texture_replacement) return;
    struct Guard {
        bool& b;
        explicit Guard(bool& ref) : b(ref) { b = true; }
        ~Guard() { b = false; }
    } guard(t_inProcessAtlas);

    void* mat = hintMat ? hintMat : GetAtlasMaterial(atlas);
    void* curTex = p_Atlas_get_texture ? p_Atlas_get_texture(atlas, nullptr) : nullptr;
    if (!curTex && mat && p_Material_get_mainTexture) {
        curTex = p_Material_get_mainTexture(mat, nullptr);
    }

    AtlasCacheEntry entry;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        auto it = g_atlasCache.find(atlas);
        if (it != g_atlasCache.end()) {
            entry = it->second;
            found = true;
        }
    }

    if (!found) {
        std::string texName = CleanName(curTex ? GetObjectName(curTex) : "");
        std::string atlasName = CleanName(GetObjectName(atlas));
        std::string manifestName = !texName.empty() ? texName : atlasName;
        if (manifestName.empty()) return;

        unity::textures::RegisterAtlas(manifestName, curTex);
        if (!texName.empty()) unity::textures::RegisterAtlas(texName, curTex);
        if (!atlasName.empty()) unity::textures::RegisterAtlas(atlasName, curTex);

        entry.manifestName = manifestName;
        entry.atlasName = atlasName;
        entry.texName = texName;
        entry.hasReplacement =
            unity::textures::HasReplacement(manifestName, true) ||
            (!texName.empty() && unity::textures::HasReplacement(texName, true)) ||
            (!atlasName.empty() && unity::textures::HasReplacement(atlasName, true));

        std::lock_guard<std::mutex> lock(g_cacheMutex);
        g_atlasCache[atlas] = entry;
    }

    if (!entry.hasReplacement || !mat) return;

    void* repTex = nullptr;
    if (!entry.texName.empty()) repTex = unity::textures::GetReplacementTexture(entry.texName, true);
    if (!repTex && !entry.atlasName.empty()) repTex = unity::textures::GetReplacementTexture(entry.atlasName, true);
    if (!repTex) repTex = unity::textures::GetReplacementTexture(entry.manifestName, true);

    if (repTex && repTex != curTex) {
        MaterialSetTextureFn setFn = o_Material_set_mainTexture ? o_Material_set_mainTexture : p_Material_set_mainTexture;
        if (setFn) setFn(mat, repTex, nullptr);

        unity::textures::ApplyAtlasOverrides(atlas, entry.manifestName);
        if (!entry.atlasName.empty() && entry.atlasName != entry.manifestName) {
            unity::textures::ApplyAtlasOverrides(atlas, entry.atlasName);
        }
    }
}

void* ProcessTextureWidget(void* tex) {
    if (!tex || !config::Snapshot().enable_texture_replacement || !metadata::IsUnityObjectAlive(tex)) {
        return tex;
    }
    const std::string name = CleanName(GetObjectName(tex));
    if (name.empty()) return tex;

    const bool isAtlas = unity::textures::IsAtlas(name, tex);
    if (void* rep = unity::textures::GetReplacementTexture(name, isAtlas)) {
        return rep;
    }
    return tex;
}

void Hook_UISprite_set_atlas(void* self, void* atlas, const void* method) {
    if (atlas) ProcessAtlas(atlas);
    if (o_UISprite_set_atlas) o_UISprite_set_atlas(self, atlas, method);
}

void* Hook_UISprite_get_material(void* self, const void* method) {
    void* mat = o_UISprite_get_material ? o_UISprite_get_material(self, method) : nullptr;
    if (self) {
        if (void* atlas = GetSpriteAtlas(self)) {
            ProcessAtlas(atlas, mat);
        }
    }
    return mat;
}

void Hook_UITexture_set_mainTexture(void* self, void* tex, const void* method) {
    if (tex) tex = ProcessTextureWidget(tex);
    if (o_UITexture_set_mainTexture) o_UITexture_set_mainTexture(self, tex, method);
}

void* Hook_UITexture_get_mainTexture(void* self, const void* method) {
    void* tex = o_UITexture_get_mainTexture ? o_UITexture_get_mainTexture(self, method) : nullptr;
    return tex ? ProcessTextureWidget(tex) : nullptr;
}

void Hook_Material_set_mainTexture(void* self, void* tex, const void* method) {
    if (tex) tex = ProcessTextureWidget(tex);
    if (o_Material_set_mainTexture) o_Material_set_mainTexture(self, tex, method);
}

}  // namespace

void ClearCache() {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    g_atlasCache.clear();
}

bool Install() {
    unity::textures::Init();

    p_Material_get_mainTexture = reinterpret_cast<MaterialGetTextureFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "get_mainTexture", 0));
    p_Material_set_mainTexture = reinterpret_cast<MaterialSetTextureFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1));
    p_Object_get_name = reinterpret_cast<GetObjectNameFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0));
    p_Atlas_get_texture = reinterpret_cast<UIAtlasGetTextureFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_texture", 0));
    p_UISprite_get_atlas = reinterpret_cast<UISpriteGetAtlasFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_atlas", 0));
    p_Atlas_get_material = reinterpret_cast<UIAtlasGetMaterialFn>(
        api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_spriteMaterial", 0));
    if (!p_Atlas_get_material) {
        p_Atlas_get_material = reinterpret_cast<UIAtlasGetMaterialFn>(
            api::GetMethodAddr("Assembly-CSharp.dll", "", "UIAtlas", "get_material", 0));
    }

    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "set_atlas", 1),
                  reinterpret_cast<void*>(&Hook_UISprite_set_atlas),
                  reinterpret_cast<void**>(&o_UISprite_set_atlas), "UISprite.set_atlas");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UISprite", "get_material", 0),
                  reinterpret_cast<void*>(&Hook_UISprite_get_material),
                  reinterpret_cast<void**>(&o_UISprite_get_material), "UISprite.get_material");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "set_mainTexture", 1),
                  reinterpret_cast<void*>(&Hook_UITexture_set_mainTexture),
                  reinterpret_cast<void**>(&o_UITexture_set_mainTexture), "UITexture.set_mainTexture");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UITexture", "get_mainTexture", 0),
                  reinterpret_cast<void*>(&Hook_UITexture_get_mainTexture),
                  reinterpret_cast<void**>(&o_UITexture_get_mainTexture), "UITexture.get_mainTexture");
    hook::Install(api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Material", "set_mainTexture", 1),
                  reinterpret_cast<void*>(&Hook_Material_set_mainTexture),
                  reinterpret_cast<void**>(&o_Material_set_mainTexture), "Material.set_mainTexture");
    return true;
}

}  // namespace eris::hooks::texture
