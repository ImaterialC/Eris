#pragma once

#include "core/logger.h"
#include "core/utf.h"
#include "il2cpp/metadata_resolver.h"

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

namespace eris::hooks::detail_ui {
using namespace il2cpp;
using Object = Il2CppObject;
using Method = const MethodInfo*;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};
static_assert(sizeof(Vec2) == 8 && sizeof(Vec3) == 12 && sizeof(Vec4) == 16,
              "Unity Vector structs must remain tight HFAs for AAPCS64");

template<class T>
T Read(const void* owner, FieldOffset field, T fallback = {}) {
    return owner && field ? *field.ConstPtr<T>(owner) : fallback;
}

struct Root {
    uintptr_t handle;
    explicit Root(void* object) : handle(object ? api::il2cpp_gchandle_new(static_cast<Object*>(object), false) : 0) {}
    Root(const Root&) = delete;
    ~Root() { if (handle) api::il2cpp_gchandle_free(handle); }
};

struct Binding {
    const char* name;
    Method method;
    void* target;
    void* detour;
    void** original;
};

template<class Fn>
Binding Candidate(Il2CppClass* owner, const char* name, const char* ret,
                  std::initializer_list<api::Parameter> args, Fn detour, Fn& original) {
    auto method = api::ResolveDeclaredInstance(owner, name, ret, args);
    return {name, method, api::GetMethodPointer(method), reinterpret_cast<void*>(detour),
            reinterpret_cast<void**>(&original)};
}

inline FieldOffset panel, clip, clipSoftness, useFloat, floatX, floatY, characterWidth, fontStyle, pivot;
inline FieldOffset finalFontSize, printedSizeField, keepCrisp, uiFontPixelSize;
inline Method requestCharacters, characterInfo, getPrintedSize, getObjName;
inline Object* (*getTransformFn)(Object*, const void*) = nullptr;
inline Object* (*getParentFn)(Object*, const void*) = nullptr;
inline Vec3 (*getLocalPosFn)(Object*, const void*) = nullptr;
inline Vec3 (*getLocalScaleFn)(Object*, const void*) = nullptr;

inline bool ResolveMetrics() {
    const auto& l = metadata::Layout();
    auto widget = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    auto uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    auto uiFont = api::GetClass("Assembly-CSharp.dll", "", "UIFont");
    pivot = metadata::TypedField(widget, "mPivot", "UIWidget+Pivot");
    if (!pivot) pivot = metadata::TypedField(widget, "mPivot", "UIWidget.Pivot");
    panel = metadata::TypedField(widget, "panel", "UIPanel");
    clip = metadata::TypedField(uiPanel, "mClipRange", "UnityEngine.Vector4");
    clipSoftness = metadata::TypedField(uiPanel, "mClipSoftness", "UnityEngine.Vector2");
    useFloat = metadata::TypedField(label, "mUseFloatSpacing", "System.Boolean");
    floatX = metadata::TypedField(label, "mFloatSpacingX", "System.Single");
    floatY = metadata::TypedField(label, "mFloatSpacingY", "System.Single");
    finalFontSize = metadata::TypedField(label, "mFinalFontSize", "System.Int32");
    printedSizeField = metadata::TypedField(label, "mPrintedSize", "System.Int32");
    keepCrisp = metadata::TypedField(label, "keepCrispWhenShrunk", "UILabel+Crispness");
    if (!keepCrisp) keepCrisp = metadata::TypedField(label, "keepCrispWhenShrunk", "UILabel.Crispness");
    uiFontPixelSize = metadata::TypedField(uiFont, "mPixelSize", "System.Single");
    getPrintedSize = api::Resolve(label, "get_printedSize", false, "UnityEngine.Vector2", {});
    getObjName = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object"),
                              "get_name", false, "System.String", {});
    getTransformFn = reinterpret_cast<Object* (*)(Object*, const void*)>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform", 0));
    getParentFn = reinterpret_cast<Object* (*)(Object*, const void*)>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent", 0));
    getLocalPosFn = reinterpret_cast<Vec3 (*)(Object*, const void*)>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition", 0));
    getLocalScaleFn = reinterpret_cast<Vec3 (*)(Object*, const void*)>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localScale", 0));
    auto hasCharacter = api::Resolve(l.fontClass, "HasCharacter", false, "System.Boolean", {"System.Char"});

    requestCharacters = api::Resolve(l.fontClass, "RequestCharactersInTexture", false, "System.Void",
        {"System.String", "System.Int32", "UnityEngine.FontStyle"});
    characterInfo = api::Resolve(l.fontClass, "GetCharacterInfo", false, "System.Boolean",
        {"System.Char", "UnityEngine.CharacterInfo&", "System.Int32", "UnityEngine.FontStyle"});
    fontStyle = metadata::TypedField(label, "mFontStyle", "UnityEngine.FontStyle");
    auto ci = api::GetClass("UnityEngine.TextRenderingModule.dll", "UnityEngine", "CharacterInfo");
    characterWidth = metadata::TypedField(ci, "width", "System.Single");
    uint32_t alignment = 0;
    int bytes = ci && api::il2cpp_class_value_size ? api::il2cpp_class_value_size(ci, &alignment) : 0;
    return characterWidth && bytes > 0 && bytes <= 128 && alignment <= 16 &&
        characterWidth.offset + sizeof(float) <= sizeof(Object) + static_cast<size_t>(bytes) &&
        panel && clip && useFloat && floatX && floatY &&
        l.uiLabel_fontSize && l.uiLabel_alignment && l.uiLabel_maxLineCount && l.uiLabel_overflow &&
        l.uiLabel_shouldBeProcessed && l.uiWidget_width && l.uiWidget_height &&
        hasCharacter && requestCharacters && characterInfo && api::il2cpp_object_new &&
        api::il2cpp_runtime_invoke && api::il2cpp_object_unbox && api::il2cpp_gchandle_new &&
        api::il2cpp_class_get_method_from_name;
}

inline Object* StockFont(Object* label) {
    const auto& l = metadata::Layout();
    // Do not call UIFont.get_dynamicFont. The getter can replace the font.
    auto direct = Read<Object*>(label, l.uiLabel_trueTypeFont);
    auto bitmap = Read<Object*>(label, l.uiLabel_bitmapFont);
    if (!l.uiLabel_trueTypeFont || !l.uiLabel_bitmapFont || (direct && bitmap)) return nullptr;
    auto font = direct;
    if (metadata::IsUnityObjectAlive(bitmap)) font = Read<Object*>(bitmap, l.uiFont_dynamicFont);
    return metadata::IsUnityObjectAlive(font) && font->klass == l.fontClass ? font : nullptr;
}

inline bool InvokeVoid(Method method, Object* target, void** args) {
    if (!method || !target) return false;
    Object* error = nullptr;
    api::il2cpp_runtime_invoke(method, target, args, &error);
    return !error;
}

inline bool ComputePanelRelativeX(Object* label, Object* targetPanel, float& outPosX, float& outScaleX) {
    if (!getTransformFn || !getParentFn || !getLocalPosFn || !getLocalScaleFn ||
        !metadata::IsUnityObjectAlive(label) || !metadata::IsUnityObjectAlive(targetPanel)) {
        return false;
    }
    Object* labelTrans = getTransformFn(label, nullptr);
    Object* panelTrans = getTransformFn(targetPanel, nullptr);
    if (!metadata::IsUnityObjectAlive(labelTrans) || !metadata::IsUnityObjectAlive(panelTrans)) {
        return false;
    }
    float posX = 0.0f;
    float scaleX = 1.0f;
    Object* cur = labelTrans;
    for (int hop = 0; hop < 8 && cur; ++hop) {
        if (cur == panelTrans) {
            if (!std::isfinite(posX) || !std::isfinite(scaleX) || scaleX <= 0.0f) return false;
            outPosX = posX;
            outScaleX = scaleX;
            return true;
        }
        if (!metadata::IsUnityObjectAlive(cur)) return false;
        const Vec3 lp = getLocalPosFn(cur, nullptr);
        const Vec3 ls = getLocalScaleFn(cur, nullptr);
        posX = posX * ls.x + lp.x;
        scaleX *= ls.x;
        cur = getParentFn(cur, nullptr);
    }
    return false;
}

inline void EmitDetailProbe(const char* tag, Object* label, int writtenSize, int measuredSum) {
    if (log::GetLevel() != log::Level::Debug || !metadata::IsUnityObjectAlive(label)) return;
    static thread_local bool probing = false;
    if (probing) return;
    probing = true;
    struct ProbeGuard { ~ProbeGuard() { probing = false; } } guard;

    const auto& l = metadata::Layout();
    Object* bitmap = Read<Object*>(label, l.uiLabel_bitmapFont);
    Object* face = Read<Object*>(label, l.uiLabel_trueTypeFont);
    if (!metadata::IsUnityObjectAlive(face) && metadata::IsUnityObjectAlive(bitmap)) {
        face = Read<Object*>(bitmap, l.uiFont_dynamicFont);
    }
    std::string faceName = "-";
    if (getObjName && metadata::IsUnityObjectAlive(face) && api::il2cpp_runtime_invoke) {
        Object* err = nullptr;
        if (auto* s = reinterpret_cast<Il2CppString*>(api::il2cpp_runtime_invoke(getObjName, face, nullptr, &err));
            !err && s && s->length > 0) {
            faceName = api::StringToUtf8(s);
        }
    }
    const int finalSz = finalFontSize ? Read<int>(label, finalFontSize, -1) : -1;
    const int printedSz = printedSizeField ? Read<int>(label, printedSizeField, -1) : -1;
    const int st = fontStyle ? Read<int>(label, fontStyle, -1) : -1;
    const int crisp = keepCrisp ? Read<int>(label, keepCrisp, -1) : -1;
    const int uifontDef = (metadata::IsUnityObjectAlive(bitmap) && l.uiFont_dynamicFontSize)
                              ? Read<int>(bitmap, l.uiFont_dynamicFontSize, -1)
                              : -1;
    const float uifontPx = (metadata::IsUnityObjectAlive(bitmap) && uiFontPixelSize)
                               ? Read<float>(bitmap, uiFontPixelSize, -1.0f)
                               : -1.0f;
    const int w = Read<int>(label, l.uiWidget_width, -1);
    const int pv = pivot ? Read<int>(label, pivot, -1) : -1;
    float posX = 0.0f, scaleX = 1.0f;
    if (getTransformFn && getLocalPosFn && getLocalScaleFn) {
        if (auto* tr = getTransformFn(label, nullptr); metadata::IsUnityObjectAlive(tr)) {
            posX = getLocalPosFn(tr, nullptr).x;
            scaleX = getLocalScaleFn(tr, nullptr).x;
        }
    }
    float nguiW = -1.0f;
    if (getPrintedSize && api::il2cpp_runtime_invoke && api::il2cpp_object_unbox) {
        Object* err = nullptr;
        auto* box = api::il2cpp_runtime_invoke(getPrintedSize, label, nullptr, &err);
        if (!err && box) {
            if (auto* raw = static_cast<const Vec2*>(api::il2cpp_object_unbox(box)); raw && std::isfinite(raw->x)) {
                nguiW = raw->x;
            }
        }
    }
    log::Debug("[SkillProbe] tag=%s face=%s written=%d final=%d printed=%d style=%d crisp=%d "
               "bitmap=%p uifontDefault=%d uifontPx=%.3f scaleX=%.3f w=%d pivot=%d x=%.1f "
               "measured=%d ngui=%.1f",
               tag, faceName.c_str(), writtenSize, finalSz, printedSz, st, crisp,
               static_cast<void*>(bitmap), uifontDef, uifontPx, scaleX, w, pv, posX,
               measuredSum, nguiW);
}

// Unity returns an unboxed CharacterInfo through an out parameter. Field offsets
// include the boxed header, unlike the storage supplied to runtime_invoke.
struct Metrics {
    Object* font;
    int size, style;
    float spacing;
    std::unordered_map<char16_t, int> widths;

    bool Prepare(const std::u16string& text) {
        auto str = api::Utf8ToString(utf::Utf16ToUtf8(text));
        Root root(str);
        void* args[] = {str, &size, &style};
        return root.handle && metadata::IsUnityObjectAlive(font) && InvokeVoid(requestCharacters, font, args);
    }

    int Measure(char16_t code) {
        if (auto it = widths.find(code); it != widths.end()) return it->second;
        if (!metadata::IsUnityObjectAlive(font) || (code >= 0xd800 && code <= 0xdfff)) return 0;
        alignas(16) std::array<unsigned char, 128> data{};
        void* args[] = {&code, data.data(), &size, &style};
        Object* error = nullptr;
        auto result = api::il2cpp_runtime_invoke(characterInfo, font, args, &error);
        if (error || !result) return 0;
        auto ok = static_cast<const uint8_t*>(api::il2cpp_object_unbox(result));
        if (!ok || *ok != 1) return 0;
        float width;
        std::memcpy(&width, data.data() + characterWidth.offset - sizeof(Object), sizeof(width));
        if (!std::isfinite(width) || width <= 0 || width > 512) return 0;
        return widths[code] = static_cast<int>(std::ceil(width + spacing));
    }
};

}  // namespace eris::hooks::detail_ui
