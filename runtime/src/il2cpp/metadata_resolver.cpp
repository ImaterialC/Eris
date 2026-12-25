#include "il2cpp/metadata_resolver.h"

#include "core/logger.h"

#include <cstring>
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

std::string QueryUnityVersion() {
    if (!api::il2cpp_resolve_icall) return "";
    using GetVerFn = Il2CppString* (*)();
    auto fn = reinterpret_cast<GetVerFn>(api::il2cpp_resolve_icall("UnityEngine.Application::get_unityVersion()"));
    if (!fn) return "";
    Il2CppString* s = fn();
    return api::StringToUtf8(s);
}

size_t ResolveElementStride(Il2CppClass* elemKlass) {
    if (!elemKlass) return 0;
    if (api::il2cpp_class_array_element_size) {
        const int32_t sz = api::il2cpp_class_array_element_size(elemKlass);
        if (sz > 0) return static_cast<size_t>(sz);
    }
    if (api::il2cpp_class_value_size) {
        uint32_t align = 0;
        const int32_t sz = api::il2cpp_class_value_size(elemKlass, &align);
        if (sz > 0) return static_cast<size_t>(sz);
    }
    if (api::il2cpp_class_instance_size) {
        const uint32_t inst = api::il2cpp_class_instance_size(elemKlass);
        if (inst > sizeof(Il2CppObject)) {
            return static_cast<size_t>(inst - sizeof(Il2CppObject));
        }
    }
    return 0;
}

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
    g_unityVersionStr = QueryUnityVersion();
    g_layout.unityVersionCstr = g_unityVersionStr.c_str();
    log::Info("[Meta] Runtime Unity version: '%s'", g_unityVersionStr.empty() ? "(unknown)" : g_unityVersionStr.c_str());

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
    g_layout.storyMgr_commandList = TrackField(storyMgrKlass, "StoryManager.storyCommandList",
                                               {"storyCommandList", "mStoryCommandList"});
    g_layout.storyMgr_storyScene = TrackField(storyMgrKlass, "StoryManager.storyScene",
                                              {"storyScene", "_storyScene", "mStoryScene"});

    Il2CppClass* storySceneKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryScene");
    g_layout.storyScene_playStoryId = TrackField(storySceneKlass, "StoryScene.PlayStoryId",
                                                 {"<PlayStoryId>k__BackingField", "PlayStoryId", "playStoryId"});

    Il2CppClass* printKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryCommandPrint");
    g_layout.print_storyManager = TrackField(printKlass, "StoryCommandPrint.storyManager", {"storyManager"});
    g_layout.print_tutorialStoryManager = TrackField(printKlass, "StoryCommandPrint.tutorialStoryManager", {"tutorialStoryManager"});
    g_layout.print_textLabel = TrackField(printKlass, "StoryCommandPrint.textLabel", {"textLabel"});
    g_layout.print_nameLabel = TrackField(printKlass, "StoryCommandPrint.nameLabel", {"nameLabel"});
    g_layout.print_nameText = TrackField(printKlass, "StoryCommandPrint.NameText", {"<NameText>k__BackingField", "NameText"});
    g_layout.print_text = TrackField(printKlass, "StoryCommandPrint.Text", {"<Text>k__BackingField", "Text"});
    g_layout.print_newNameStr = TrackField(printKlass, "StoryCommandPrint.newNameStr", {"newNameStr"});
    g_layout.print_newTextStr = TrackField(printKlass, "StoryCommandPrint.newTextStr", {"newTextStr"});

    // StoryCommandData element struct metadata
    Il2CppClass* cmdDataKlass = api::GetClass("Assembly-CSharp.dll", "Elements", "StoryCommandData");
    if (!cmdDataKlass) {
        cmdDataKlass = api::GetClass("Assembly-CSharp.dll", "", "StoryCommandData");
    }
    if (cmdDataKlass) {
        g_layout.storyCmd_stride = ResolveElementStride(cmdDataKlass);
        g_layout.storyCmd_stride_valid = (g_layout.storyCmd_stride > 0);
        g_layout.storyCmd_name = TrackField(cmdDataKlass, "StoryCommandData.name", {"name", "Name", "commandName"});
        g_layout.storyCmd_args = TrackField(cmdDataKlass, "StoryCommandData.args", {"args", "Args", "commandArgs"});
        g_layout.storyCmd_category = TrackField(cmdDataKlass, "StoryCommandData.category", {"category", "Category"});
        g_layout.storyCmd_number = TrackField(cmdDataKlass, "StoryCommandData.number", {"number", "Number", "commandNumber"});
    }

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

void EnsureStoryListLayout(void* pCommandList) {
    if (!pCommandList || !api::il2cpp_object_get_class) return;
    Il2CppClass* listKlass = api::il2cpp_object_get_class(static_cast<Il2CppObject*>(pCommandList));
    if (!listKlass) return;

    if (!g_layout.list_items) {
        g_layout.list_items = ResolveField(listKlass, {"_items"});
    }
    if (!g_layout.list_size) {
        g_layout.list_size = ResolveField(listKlass, {"_size"});
    }

    if (!g_layout.storyCmd_stride_valid && g_layout.list_items && api::il2cpp_class_get_element_class) {
        void* itemsArr = *g_layout.list_items.Ptr<void*>(pCommandList);
        if (itemsArr) {
            Il2CppClass* arrKlass = api::il2cpp_object_get_class(static_cast<Il2CppObject*>(itemsArr));
            Il2CppClass* elemKlass = arrKlass ? api::il2cpp_class_get_element_class(arrKlass) : nullptr;
            if (elemKlass) {
                g_layout.storyCmd_stride = ResolveElementStride(elemKlass);
                g_layout.storyCmd_stride_valid = (g_layout.storyCmd_stride > 0);
                if (!g_layout.storyCmd_name) g_layout.storyCmd_name = ResolveField(elemKlass, {"name", "Name", "commandName"});
                if (!g_layout.storyCmd_args) g_layout.storyCmd_args = ResolveField(elemKlass, {"args", "Args", "commandArgs"});
                if (!g_layout.storyCmd_category) g_layout.storyCmd_category = ResolveField(elemKlass, {"category", "Category"});
                if (!g_layout.storyCmd_number) g_layout.storyCmd_number = ResolveField(elemKlass, {"number", "Number", "commandNumber"});
                log::Info("[Meta] Derived StoryCommandData stride=%zu from live list element class.", g_layout.storyCmd_stride);
            }
        }
    }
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
    if (!items || count < 0) return false;
    if (outItemsArray) *outItemsArray = items;
    if (outCount) *outCount = count;
    return true;
}

}  // namespace eris::il2cpp::metadata
