#pragma once

#include "core/utf.h"
#include "il2cpp/metadata_resolver.h"

#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace eris::hooks::detail_ui {
using namespace il2cpp;
using Object = Il2CppObject;
using Method = const MethodInfo*;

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

inline FieldOffset panel, clip, useFloat, floatX, floatY, characterWidth, fontStyle, pivot;
inline Method requestCharacters, characterInfo;

inline bool ResolveMetrics() {
    const auto& l = metadata::Layout();
    auto widget = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    auto uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    pivot = metadata::TypedField(widget, "mPivot", "UIWidget+Pivot");
    if (!pivot) pivot = metadata::TypedField(widget, "mPivot", "UIWidget.Pivot");
    panel = metadata::TypedField(widget, "panel", "UIPanel");
    clip = metadata::TypedField(uiPanel, "mClipRange", "UnityEngine.Vector4");
    useFloat = metadata::TypedField(label, "mUseFloatSpacing", "System.Boolean");
    floatX = metadata::TypedField(label, "mFloatSpacingX", "System.Single");
    floatY = metadata::TypedField(label, "mFloatSpacingY", "System.Single");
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
