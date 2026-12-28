#include "il2cpp/metadata_resolver.h"

#include "core/logger.h"

#include <cstring>
#include <atomic>
#include <string>

namespace eris::il2cpp::metadata {

namespace {

GameLayout g_layout;
std::string g_unityVersionStr;

FieldOffset TrackField(Il2CppClass* klass,
                       const char* label,
                       std::initializer_list<const char*> candidates,
                       bool critical = false) {
    ++g_layout.totalFields;
    FieldOffset res = ResolveField(klass, candidates);
    if (res.valid) {
        ++g_layout.resolvedFields;
        log::Debug("[Meta] %s -> 0x%zx", label, res.offset);
    } else if (critical) {
        log::Error("[Meta] Unresolved CRITICAL field: %s", label);
    } else {
        log::Warn("[Meta] Unresolved optional field: %s (affected sub-feature degraded)", label);
    }
    return res;
}

FieldOffset FindFieldBySubstring(Il2CppClass* klass, std::initializer_list<const char*> needles) {
    if (!klass || !api::il2cpp_class_get_fields || !api::il2cpp_field_get_name || !api::il2cpp_field_get_offset) {
        return {};
    }
    for (Il2CppClass* c = klass; c != nullptr;
         c = api::il2cpp_class_get_parent ? api::il2cpp_class_get_parent(c) : nullptr) {
        void* iter = nullptr;
        FieldInfo* f = nullptr;
        while ((f = api::il2cpp_class_get_fields(c, &iter)) != nullptr) {
            const char* name = api::il2cpp_field_get_name(f);
            if (!name) continue;
            for (const char* needle : needles) {
                if (std::strstr(name, needle) != nullptr) {
                    return FieldOffset{api::il2cpp_field_get_offset(f), true};
                }
            }
        }
    }
    return {};
}

std::atomic<bool> versionReady{false};
const MethodInfo* getVersion = nullptr;
const MethodInfo* getFrame = nullptr;
}  // namespace

FieldOffset ResolveField(Il2CppClass* klass, std::initializer_list<const char*> candidates) {
    if (!klass || !api::il2cpp_class_get_field_from_name || !api::il2cpp_field_get_offset) {
        return {};
    }
    for (Il2CppClass* c = klass; c != nullptr;
         c = api::il2cpp_class_get_parent ? api::il2cpp_class_get_parent(c) : nullptr) {
        for (const char* name : candidates) {
            if (!name) continue;
            FieldInfo* field = api::il2cpp_class_get_field_from_name(c, name);
            if (field) {
                return FieldOffset{api::il2cpp_field_get_offset(field), true};
            }
        }
    }
    return {};
}

void ResolveAll() {
    g_layout = GameLayout{};
    versionReady.store(false);
    g_unityVersionStr.clear();
    auto unity = [](const char* name) {
        return api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", name);
    };
    getVersion = api::Resolve(unity("Application"), "get_unityVersion", true, "System.String", {});
    getFrame = api::Resolve(unity("Time"), "get_frameCount", true, "System.Int32", {});

    // Cached Unity classes
    g_layout.customUILabelClass = api::GetClass("Assembly-CSharp.dll", "Elements", "CustomUILabel");
    g_layout.fontClass = api::GetClass("UnityEngine.TextRenderingModule.dll", "UnityEngine", "Font");
    if (!g_layout.fontClass) {
        g_layout.fontClass = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Font");
    }
    g_layout.texture2DClass = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D");
    g_layout.byteClass = api::GetClass("mscorlib.dll", "System", "Byte");
    g_layout.assetBundleClass = api::GetClass("UnityEngine.AssetBundleModule.dll", "UnityEngine", "AssetBundle");
    if (!g_layout.assetBundleClass) {
        g_layout.assetBundleClass = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "AssetBundle");
    }

    // UnityEngine.Object
    Il2CppClass* unityObjKlass = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
    g_layout.obj_cachedPtr = TrackField(unityObjKlass, "UnityEngine.Object.m_CachedPtr", {"m_CachedPtr"}, true);

    // List<T> defaults verified from any generic List class if available
    Il2CppClass* listKlass = api::GetClass("mscorlib.dll", "System.Collections.Generic", "List`1");
    if (listKlass) {
        g_layout.list_items = ResolveField(listKlass, {"_items"});
        g_layout.list_size = ResolveField(listKlass, {"_size"});
    }

    // UILabel / UIWidget / UIFont
    Il2CppClass* uiWidgetKlass = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    g_layout.uiWidget_width = TrackField(uiWidgetKlass, "UIWidget.mWidth", {"mWidth", "width"});
    g_layout.uiWidget_height = TrackField(uiWidgetKlass, "UIWidget.mHeight", {"mHeight", "height"});

    Il2CppClass* uiLabelKlass = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    g_layout.uiLabel_text = TrackField(uiLabelKlass, "UILabel.mText", {"mText", "text"}, true);
    g_layout.uiLabel_fontSize = TrackField(uiLabelKlass, "UILabel.mFontSize", {"mFontSize"});
    g_layout.uiLabel_alignment = TrackField(uiLabelKlass, "UILabel.mAlignment", {"mAlignment"});
    g_layout.uiLabel_maxLineCount = TrackField(uiLabelKlass, "UILabel.mMaxLineCount", {"mMaxLineCount"});
    g_layout.uiLabel_overflow = TrackField(uiLabelKlass, "UILabel.mOverflow", {"mOverflow"});
    g_layout.uiLabel_spacingX = TrackField(uiLabelKlass, "UILabel.mSpacingX", {"mSpacingX"});
    g_layout.uiLabel_spacingY = TrackField(uiLabelKlass, "UILabel.mSpacingY", {"mSpacingY"});
    g_layout.uiLabel_overflowEllipsis = TrackField(uiLabelKlass, "UILabel.mOverflowEllipsis", {"mOverflowEllipsis"});
    g_layout.uiLabel_trueTypeFont = TrackField(uiLabelKlass, "UILabel.mTrueTypeFont", {"mTrueTypeFont"});
    g_layout.uiLabel_bitmapFont = TrackField(uiLabelKlass, "UILabel.mFont", {"mFont"});
    g_layout.uiLabel_material = TrackField(uiLabelKlass, "UILabel.mMaterial", {"mMaterial", "mMat"});
    g_layout.uiLabel_isRuby = TrackField(uiLabelKlass, "UILabel.mIsRuby", {"mIsRuby", "isRuby"});
    g_layout.uiLabel_isDot = TrackField(uiLabelKlass, "UILabel.mIsDot", {"mIsDot", "isDot"});
    g_layout.uiLabel_shouldBeProcessed = TrackField(uiLabelKlass, "UILabel.mShouldBeProcessed", {"mShouldBeProcessed"});

    Il2CppClass* uiFontKlass = api::GetClass("Assembly-CSharp.dll", "", "UIFont");
    g_layout.uiFont_dynamicFont = TrackField(uiFontKlass, "UIFont.mDynamicFont", {"mDynamicFont"});
    g_layout.uiFont_dynamicFontSize = TrackField(uiFontKlass, "UIFont.mDynamicFontSize", {"mDynamicFontSize"});

    // Elements.CustomUILabel
    g_layout.customLabel_strTextId = TrackField(g_layout.customUILabelClass, "CustomUILabel.strTextId",
                                                {"strTextId", "_strTextId", "textIdName"});
    g_layout.customLabel_curTextId = TrackField(g_layout.customUILabelClass, "CustomUILabel.curTextId",
                                                {"curTextId", "_curTextId", "mTextId", "textId"});
    g_layout.customLabel_isInit = TrackField(g_layout.customUILabelClass, "CustomUILabel.isInit",
                                             {"isInit", "_isInit"});
    g_layout.customLabel_trueTypeFont = TrackField(g_layout.customUILabelClass, "CustomUILabel.mTrueTypeFont",
                                                   {"mTrueTypeFont", "defaultFont", "trueTypeFont"});
    g_layout.customLabel_dynamicFont = TrackField(g_layout.customUILabelClass, "CustomUILabel.mDynamicFont",
                                                  {"mDynamicFont", "dynamicFont", "mDefaultTrueTypeFont"});

    // Elements.PartsEquipmentDetail
    Il2CppClass* equipKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsEquipmentDetail");
    g_layout.equipDetail_alertTable = TrackField(equipKlass, "PartsEquipmentDetail.alertTable",
                                                 {"alertTable", "_alertTable", "mAlertTable"});

    // Story classes
    Il2CppClass* storyMgrKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryManager");
    g_layout.storyMgr_commandList = TypedField(storyMgrKlass, "storyCommandList",
        "System.Collections.Generic.List<Elements.CommandStruct>");
    g_layout.storyMgr_storyScene = TypedField(storyMgrKlass, "<StoryScene>k__BackingField", "Elements.StoryScene");
    for (auto name : {"storyScene", "_storyScene", "mStoryScene"})
        if (!g_layout.storyMgr_storyScene)
            g_layout.storyMgr_storyScene = TypedField(storyMgrKlass, name, "Elements.StoryScene");
    auto scene = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryScene");
    g_layout.storyScene_playStoryId = TypedField(scene, "<PlayStoryId>k__BackingField", "System.Int32");

    Il2CppClass* printKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryCommandPrint");
    g_layout.print_storyManager = TypedField(printKlass, "storyManager", "Elements.StoryManager");
    g_layout.print_tutorialStoryManager = TypedField(printKlass, "tutorialStoryManager", "Elements.TutorialStoryManager");
    g_layout.print_textLabel = TypedField(printKlass, "textLabel", "Elements.CustomUILabel");
    g_layout.print_nameLabel = TypedField(printKlass, "nameLabel", "Elements.CustomUILabel");
    g_layout.print_nameText = TrackField(printKlass, "StoryCommandPrint.NameText", {"<NameText>k__BackingField", "NameText"});
    g_layout.print_text = TrackField(printKlass, "StoryCommandPrint.Text", {"<Text>k__BackingField", "Text"});
    g_layout.print_newNameStr = TrackField(printKlass, "StoryCommandPrint.newNameStr", {"newNameStr"});
    g_layout.print_newTextStr = TrackField(printKlass, "StoryCommandPrint.newTextStr", {"newTextStr"});

    // StoryLogInfo (StoryLogContainer inner or Elements namespace)
    Il2CppClass* logInfoKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryLogInfo");
    if (!logInfoKlass) {
        logInfoKlass = api::GetClass("Assembly-CSharp.dll", "Elements.StoryLogContainer", "StoryLogInfo");
    }
    if (logInfoKlass) {
        g_layout.logInfo_commandIndex = TrackField(logInfoKlass, "StoryLogInfo.commandIndex",
                                                   {"CommandIndex", "commandIndex", "<CommandIndex>k__BackingField"});
        g_layout.logInfo_name = TrackField(logInfoKlass, "StoryLogInfo.name",
                                           {"Name", "name", "SpeakerName", "<Name>k__BackingField"});
        if (!g_layout.logInfo_name) {
            g_layout.logInfo_name = FindFieldBySubstring(logInfoKlass, {"Name", "name"});
        }
        g_layout.logInfo_text = TrackField(logInfoKlass, "StoryLogInfo.text",
                                           {"Text", "text", "Message", "<Text>k__BackingField"});
        if (!g_layout.logInfo_text) {
            g_layout.logInfo_text = FindFieldBySubstring(logInfoKlass, {"Text", "text", "Message"});
        }
    }

    // UISprite / UIAtlas / UISpriteData
    Il2CppClass* uiSpriteKlass = api::GetClass("Assembly-CSharp.dll", "", "UISprite");
    g_layout.uiSprite_atlas = TrackField(uiSpriteKlass, "UISprite.mAtlas", {"mAtlas", "atlas"});

    Il2CppClass* uiAtlasKlass = api::GetClass("Assembly-CSharp.dll", "", "UIAtlas");
    g_layout.uiAtlas_material = TrackField(uiAtlasKlass, "UIAtlas.material", {"material", "mMaterial"});
    g_layout.uiAtlas_spriteList = TrackField(uiAtlasKlass, "UIAtlas.mSprites", {"mSprites", "spriteList"});

    Il2CppClass* spdKlass = api::GetClass("Assembly-CSharp.dll", "", "UISpriteData");
    g_layout.spd_name = TrackField(spdKlass, "UISpriteData.name", {"name"});
    g_layout.spd_x = TrackField(spdKlass, "UISpriteData.x", {"x"});
    g_layout.spd_y = TrackField(spdKlass, "UISpriteData.y", {"y"});
    g_layout.spd_width = TrackField(spdKlass, "UISpriteData.width", {"width"});
    g_layout.spd_height = TrackField(spdKlass, "UISpriteData.height", {"height"});
    g_layout.spd_borderLeft = TrackField(spdKlass, "UISpriteData.borderLeft", {"borderLeft"});
    g_layout.spd_borderRight = TrackField(spdKlass, "UISpriteData.borderRight", {"borderRight"});
    g_layout.spd_borderTop = TrackField(spdKlass, "UISpriteData.borderTop", {"borderTop"});
    g_layout.spd_borderBottom = TrackField(spdKlass, "UISpriteData.borderBottom", {"borderBottom"});
    g_layout.spd_paddingLeft = TrackField(spdKlass, "UISpriteData.paddingLeft", {"paddingLeft"});
    g_layout.spd_paddingRight = TrackField(spdKlass, "UISpriteData.paddingRight", {"paddingRight"});
    g_layout.spd_paddingTop = TrackField(spdKlass, "UISpriteData.paddingTop", {"paddingTop"});
    g_layout.spd_paddingBottom = TrackField(spdKlass, "UISpriteData.paddingBottom", {"paddingBottom"});

    log::Info("[Meta] Resolved %zu/%zu metadata fields (storyCmd_stride=%zu, valid=%d).",
              g_layout.resolvedFields, g_layout.totalFields,
              g_layout.storyCmd_stride, g_layout.storyCmd_stride_valid ? 1 : 0);
}

const GameLayout& Layout() {
    return g_layout;
}

bool VersionReady() { return versionReady.load(); }

void TickVersion() {
    if (VersionReady()) return;
    static int attempts = 0, lastFrame = -1;
    Il2CppObject* error = nullptr;
    bool retry = false;
    if (getVersion && api::il2cpp_runtime_invoke) {
        if (getFrame && api::il2cpp_object_unbox) {
            auto box = api::il2cpp_runtime_invoke(getFrame, nullptr, nullptr, &error);
            if (!error && box) {
                if (auto raw = api::il2cpp_object_unbox(box)) {
                    int frame = *static_cast<int*>(raw);
                    if (lastFrame == frame) return;
                    lastFrame = frame;
                    retry = true;
                }
            }
        }
        error = nullptr;
        auto result = api::il2cpp_runtime_invoke(getVersion, nullptr, nullptr, &error);
        if (!error && result)
            g_unityVersionStr = api::StringToUtf8(reinterpret_cast<Il2CppString*>(result));
        if (g_unityVersionStr.empty() && retry && ++attempts < 60) return;
    }
    g_layout.unityVersionCstr = g_unityVersionStr.c_str();
    log::Info("[330] Unity version %s", g_unityVersionStr.empty() ? "unknown" : g_layout.unityVersionCstr);
    versionReady.store(true);
}

FieldOffset TypedField(Il2CppClass* c, const char* name, const char* type) {
    if (!api::il2cpp_field_get_type || !api::il2cpp_class_get_field_from_name ||
        !api::il2cpp_field_get_offset || !api::il2cpp_class_get_parent) return {};
    for (; c; c = api::il2cpp_class_get_parent(c)) {
        auto f = api::il2cpp_class_get_field_from_name(c, name);
        if (!f) continue;
        auto t = api::TypeName(api::il2cpp_field_get_type(f));
        size_t offset = api::il2cpp_field_get_offset(f);
        log::Info("[330] field %s %s +%zu", t.c_str(), name, offset);
        return {offset, t == type && offset >= sizeof(Il2CppObject) && offset < 65536};
    }
    return {};
}

bool EnsureStoryListLayout(void* list) {
    if (!list || !api::il2cpp_class_get_element_class || !api::il2cpp_class_value_size ||
        !api::il2cpp_class_array_element_size || !api::il2cpp_class_is_valuetype ||
        !api::il2cpp_class_is_enum || !api::il2cpp_class_from_type) return false;
    auto c = static_cast<Il2CppObject*>(list)->klass;
    auto items = ResolveField(c, {"_items"}), size = ResolveField(c, {"_size"});
    auto& l = g_layout;
    if (!items || !size || (l.list_items && items.offset != l.list_items.offset) ||
        (l.list_size && size.offset != l.list_size.offset)) return false;
    if (!l.list_items) l.list_items = items;
    if (!l.list_size) l.list_size = size;
    void* array = nullptr;
    if (!ReadListHeader(list, &array, nullptr)) return false;
    auto element = api::il2cpp_class_get_element_class(static_cast<Il2CppArray*>(array)->klass);
    if (!element || element != api::GetClass("Assembly-CSharp.dll","Elements","CommandStruct") ||
        !api::il2cpp_class_is_valuetype(element)) return false;
    if (l.storyCmd_stride_valid) return true;
    uint32_t align = 0;
    int stride = api::il2cpp_class_value_size(element, &align);
    if (stride <= 0 || stride > 4096 || !align || stride % align ||
        reinterpret_cast<uintptr_t>(ArrayData(array)) % align ||
        api::il2cpp_class_array_element_size(element) != stride) return false;
    auto field = [&](const char* name, const char* type, FieldOffset& out, size_t& width) {
        out = TypedField(element, name, type);
        if (!out) return false;
        out.offset -= sizeof(Il2CppObject);
        if (!width) {
            auto f = api::il2cpp_class_get_field_from_name(element, name);
            auto e = api::il2cpp_class_from_type(api::il2cpp_field_get_type(f));
            if (!e || !api::il2cpp_class_is_enum(e)) return false;
            uint32_t a = 0;
            width = api::il2cpp_class_value_size(e, &a);
            if ((width != 1 && width != 2 && width != 4) || a != width) return false;
        }
        return out.offset % width == 0 && out.offset + width <= size_t(stride);
    };
    size_t ref = sizeof(void*), category = 0, number = 0;
    if (!field("Name", "System.String", l.storyCmd_name, ref) ||
        !field("Args", "System.Collections.Generic.List<System.String>", l.storyCmd_args, ref) ||
        !field("Category", "Elements.CommandCategory", l.storyCmd_category, category) ||
        !field("Number", "Elements.CommandNumber", l.storyCmd_number, number)) return false;
    l.storyCmd_numberWidth = number;
    l.storyCmd_stride = stride;
    l.storyCmd_stride_valid = true;
    log::Info("[330] CommandStruct stride=%d alignment=%u enums=%zu/%zu", stride, align, category, number);
    return true;
}

void* GetUnityCachedPtr(const void* obj) {
    if (!obj || !g_layout.obj_cachedPtr) return nullptr;
    return *g_layout.obj_cachedPtr.ConstPtr<void*>(obj);
}

bool IsUnityObjectAlive(const void* obj) {
    return GetUnityCachedPtr(obj) != nullptr;
}

bool ReadListHeader(const void* listObj, void** outItemsArray, int32_t* outCount) {
    if (!listObj || !g_layout.list_items || !g_layout.list_size) {
        return false;
    }
    void* items = *g_layout.list_items.ConstPtr<void*>(listObj);
    const int32_t count = *g_layout.list_size.ConstPtr<int32_t>(listObj);
    if (!items || count < 0 || static_cast<Il2CppArray*>(items)->bounds ||
        uintptr_t(count) > static_cast<Il2CppArray*>(items)->max_length) return false;
    if (outItemsArray) *outItemsArray = items;
    if (outCount) *outCount = count;
    return true;
}

}  // namespace eris::il2cpp::metadata
