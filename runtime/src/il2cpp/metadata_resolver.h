#pragma once

#include "il2cpp/il2cpp_api.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace eris::il2cpp {

struct FieldOffset {
    size_t offset = 0;
    bool valid = false;

    explicit operator bool() const { return valid; }

    template <typename T>
    T* Ptr(void* obj) const {
        return reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(obj) + offset);
    }

    template <typename T>
    const T* ConstPtr(const void* obj) const {
        return reinterpret_cast<const T*>(reinterpret_cast<uintptr_t>(obj) + offset);
    }
};

struct GameLayout {
    // UnityEngine.Object
    FieldOffset obj_cachedPtr;

    // UILabel / UIWidget / UIFont
    FieldOffset uiWidget_width;
    FieldOffset uiWidget_height;
    FieldOffset uiLabel_text;
    FieldOffset uiLabel_fontSize;
    FieldOffset uiLabel_alignment;
    FieldOffset uiLabel_maxLineCount;
    FieldOffset uiLabel_overflow;
    FieldOffset uiLabel_spacingX;
    FieldOffset uiLabel_spacingY;
    FieldOffset uiLabel_overflowEllipsis;
    FieldOffset uiLabel_trueTypeFont;
    FieldOffset uiLabel_bitmapFont;
    FieldOffset uiLabel_material;
    FieldOffset uiLabel_isRuby;
    FieldOffset uiLabel_isDot;
    FieldOffset uiLabel_shouldBeProcessed;
    FieldOffset uiFont_dynamicFont;
    FieldOffset uiFont_dynamicFontSize;

    // Elements.CustomUILabel
    FieldOffset customLabel_strTextId;
    FieldOffset customLabel_curTextId;
    FieldOffset customLabel_isInit;
    FieldOffset customLabel_dynamicFont;
    FieldOffset customLabel_trueTypeFont;

    // Elements.PartsEquipmentDetail
    FieldOffset equipDetail_alertTable;

    // Elements.StoryManager / StoryScene / StoryCommandPrint / StoryLogInfo
    FieldOffset storyMgr_commandList;
    FieldOffset storyMgr_storyScene;
    FieldOffset storyScene_playStoryId;

    FieldOffset print_storyManager;
    FieldOffset print_tutorialStoryManager;
    FieldOffset print_textLabel;
    FieldOffset print_nameLabel;
    FieldOffset print_nameText;
    FieldOffset print_text;
    FieldOffset print_newNameStr;
    FieldOffset print_newTextStr;

    // Story-specific layout validated together with CommandStruct.
    FieldOffset storyItems;
    FieldOffset storySize;

    // CommandStruct element struct layout
    size_t storyCmd_numberWidth = 0;
    size_t storyCmd_stride = 0;
    bool storyCmd_stride_valid = false;
    FieldOffset storyCmd_name;
    FieldOffset storyCmd_args;
    FieldOffset storyCmd_category;
    FieldOffset storyCmd_number;

    // StoryLogInfo
    FieldOffset logInfo_commandIndex;
    FieldOffset logInfo_name;
    FieldOffset logInfo_text;

    // UISprite / UIAtlas / UISpriteData
    FieldOffset uiSprite_atlas;
    FieldOffset uiAtlas_material;
    FieldOffset uiAtlas_spriteList;
    FieldOffset spd_name;
    FieldOffset spd_x;
    FieldOffset spd_y;
    FieldOffset spd_width;
    FieldOffset spd_height;
    FieldOffset spd_borderLeft;
    FieldOffset spd_borderRight;
    FieldOffset spd_borderTop;
    FieldOffset spd_borderBottom;
    FieldOffset spd_paddingLeft;
    FieldOffset spd_paddingRight;
    FieldOffset spd_paddingTop;
    FieldOffset spd_paddingBottom;

    // Cached classes
    Il2CppClass* customUILabelClass = nullptr;
    Il2CppClass* fontClass = nullptr;
    Il2CppClass* texture2DClass = nullptr;
    Il2CppClass* spriteDataClass = nullptr;
    Il2CppClass* byteClass = nullptr;
    Il2CppClass* assetBundleClass = nullptr;

    // Cached runtime Unity version string (e.g. "6000.0.75f1")
    const char* unityVersionCstr = "";

    size_t resolvedFields = 0;
    size_t totalFields = 0;
};

namespace metadata {

// Resolves all GameLayout fields via IL2CPP metadata (walking inheritance chain).
// Zero raw hardcoded fallback offsets — unresolved fields stay valid=false so hooks degrade safely.
void ResolveAll();
const GameLayout& Layout();

// Dynamically resolves List<T> layout and CommandStruct element stride from a live instance.
void TickVersion();
bool VersionReady();
FieldOffset TypedField(Il2CppClass* owner, const char* name, const char* type);
bool EnsureStoryListLayout(void* pCommandList);

// Helper: walk inheritance chain for any candidate field name.
FieldOffset ResolveField(Il2CppClass* klass, std::initializer_list<const char*> candidates);

// Helper: read UnityEngine.Object.m_CachedPtr safely (returns true iff native backing ptr != null).
bool IsUnityObjectAlive(const void* obj);
void* GetUnityCachedPtr(const void* obj);

bool ReadStoryListHeader(const void* list, void** items, int32_t* count);
// Read a live List<T>. Publish the array and count only after verifying T.
bool ReadListHeader(const void* list, Il2CppClass* expectedElement, void** items,
                    int32_t* count, const char** rejection = nullptr);

// Helper: compute array element data pointer (`Il2CppArray + sizeof(Il2CppArray)` = 32 on 64-bit).
inline void* ArrayData(void* arrayObj) {
    return reinterpret_cast<uint8_t*>(arrayObj) + sizeof(Il2CppArray);
}

}  // namespace metadata

}  // namespace eris::il2cpp
