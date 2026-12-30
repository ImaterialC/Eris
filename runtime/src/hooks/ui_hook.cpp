#include "hooks/ui_hook.h"
#include "hooks/texture_hook.h"
#include "modules/registry.h"
#include "hooks/monster_probe.h"
#include "hooks/story_hook.h"

#include "core/config.h"
#include "core/logger.h"
#include "core/text_utils.h"
#include "core/utf.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "hooks/graphics_hook.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include "unity/font_manager.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace eris::hooks::ui {

namespace {

using namespace il2cpp;

// ARM64 AAPCS64 HFA Vector3 (passed and returned directly in s0, s1, s2).
struct Vector3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

static_assert(sizeof(Vector3) == 12, "Vector3 must remain 12-byte HFA for AAPCS64");

using SetTextFn = void (*)(Il2CppObject* self, Il2CppString* value, const void* method);
using CustomSetTextArgsFn = void (*)(Il2CppObject* self, Il2CppString* str, void* args, const void* method);
using ProcessText2Fn = void (*)(Il2CppObject* self, bool legacyMode, bool full, const void* method);
using OnDisableFn = void (*)(Il2CppObject* self, const void* method);
using LateUpdateFn = void (*)(Il2CppObject* self, const void* method);
using ConstTextNameFn = Il2CppString* (*)(int32_t textId, const void* method);
using ConstTextFormatFn = Il2CppString* (*)(int32_t textId, void* args, const void* method);
using GetTransformFn = Il2CppObject* (*)(Il2CppObject* self, const void* method);
using GetParentFn = Il2CppObject* (*)(Il2CppObject* self, const void* method);
using GetNameFn = Il2CppString* (*)(Il2CppObject* self, const void* method);
using GetGameObjectFn = Il2CppObject* (*)(Il2CppObject* comp, const void* method);
using GetActiveSelfFn = bool (*)(Il2CppObject* go, const void* method);
using SetActiveFn = void (*)(Il2CppObject* self, bool isActive, const void* method);
using SetInfoFn = void (*)(Il2CppObject* self, const void* method);
using SetAlertFn = void (*)(Il2CppObject* self, bool icon, int32_t textId, void* arg, const void* method);

// Strict AAPCS64 / SysV x86_64 by-value HFA Vector3 calling convention (NO hidden return ptr).
using GetLocalPositionFn = Vector3 (*)(void* transform, const void* method);
using SetLocalPositionFn = void (*)(void* transform, Vector3 value, const void* method);

SetTextFn o_UILabel_set_text = nullptr;
SetTextFn o_CustomUILabel_set_text = nullptr;
SetTextFn o_UIText_set_text = nullptr;
CustomSetTextArgsFn o_CustomUILabel_SetText = nullptr;
ProcessText2Fn o_UILabel_ProcessText2 = nullptr;
OnDisableFn o_UILabel_OnDisable = nullptr;
LateUpdateFn o_UIPanel_LateUpdate = nullptr;
ConstTextNameFn o_ConstText_Name = nullptr;
ConstTextFormatFn o_ConstText_Format = nullptr;
SetInfoFn o_PartsEquip_setInfo = nullptr;
SetAlertFn o_PartsEquip_setAlert = nullptr;
SetActiveFn o_SetActive_Go = nullptr;
SetActiveFn o_SetActive_Mono = nullptr;

GetTransformFn p_Component_get_transform = nullptr;
GetParentFn p_Transform_get_parent = nullptr;
GetNameFn p_Object_get_name = nullptr;
GetLocalPositionFn p_Transform_get_localPosition = nullptr;
SetLocalPositionFn p_Transform_set_localPosition = nullptr;
const MethodInfo* rowSetPosition = nullptr;
const MethodInfo* rowMarkChanged = nullptr;
GetGameObjectFn p_Component_get_gameObject = nullptr;
GetActiveSelfFn p_GameObject_get_activeSelf = nullptr;

FieldOffset useFloat, floatX, floatY;

// A snapshot can outlive the original managed field assignment. Keep its
// references rooted, and still check native Unity lifetime before restoring.
struct SavedRef {
    uintptr_t handle = 0;
    SavedRef() = default;
    SavedRef(const SavedRef&) = delete;
    ~SavedRef() { if (handle) api::il2cpp_gchandle_free(handle); }
    bool capture(Il2CppObject* lbl, FieldOffset field) {
        auto obj = field ? *field.Ptr<Il2CppObject*>(lbl) : nullptr;
        if (!obj) return true;
        handle = api::il2cpp_gchandle_new(obj, false);
        return handle != 0;
    }
    void restore(Il2CppObject* lbl, FieldOffset field) const {
        if (!field) return;
        auto obj = handle ? api::il2cpp_gchandle_get_target(handle) : nullptr;
        if (!metadata::IsUnityObjectAlive(obj)) obj = nullptr;
        api::il2cpp_gc_wbarrier_set_field(lbl, field.Ptr<void*>(lbl), obj);
    }
};
struct FontRefs {
    SavedRef bitmap, direct, material, custom, dynamic;
    void restore(Il2CppObject* lbl) const {
        if (!metadata::IsUnityObjectAlive(lbl)) return;
        const auto& l = metadata::Layout();
        bitmap.restore(lbl, l.uiLabel_bitmapFont);
        direct.restore(lbl, l.uiLabel_trueTypeFont);
        material.restore(lbl, l.uiLabel_material);
        if (lbl->klass == l.customUILabelClass) {
            custom.restore(lbl, l.customLabel_trueTypeFont);
            dynamic.restore(lbl, l.customLabel_dynamicFont);
        }
    }
};

struct LabelLayoutSnapshot {
    bool valid = false;
    int32_t fontSize = 0;
    int32_t alignment = 0;
    int32_t maxLineCount = 0;
    int32_t overflow = 0;
    int32_t spacingX = 0;
    int32_t spacingY = 0;
    bool overflowEllipsis = false;
    int32_t width = 0;
    int32_t height = 0;
    float fractionalX = 0, fractionalY = 0;
    int32_t rawSize = 0;
    std::unique_ptr<FontRefs> fonts;
};

struct TrackedLabelInfo {
    void* cachedPtr = nullptr;
    std::string hierarchyPath;
    std::string lastAppliedText;
    int32_t constTextId = 0;
    bool hasCustomTextId = false;
    bool origIsRuby = false;
    bool origIsDot = false;
    bool clearedAnnotations = false;
    bool hasAppliedSettings = false;
    bool hasAppliedOffset = false;
    bool hasOrigLocalPos = false;
    Vector3 origLocalPos{};
    LabelLayoutSnapshot origLayout;
    std::optional<MonsterRow> monster;
};

struct StoryLabelState {
    void* cachedPtr = nullptr;
    LabelLayoutSnapshot snapshot;
    bool initialized = false;
    int32_t origFontSize = 0;
    bool hasOrigLocalPos = false;
    Vector3 origLocalPos{};
};

struct LastConstTextEval {
    Il2CppString* returnedPtr = nullptr;
    std::string origJp;
    int32_t textId = 0;
    bool wasTranslated = false;
    bool isFormatted = false;
};

constexpr size_t kMaxTrackedLabels = 8192;

std::mutex g_storyLabelsMutex;
void* g_storyTextLabel = nullptr;
void* g_storyNameLabel = nullptr;
std::unordered_set<void*> g_storyLabels;
std::unordered_map<void*, StoryLabelState> g_storyLabelStates;

std::mutex g_trackedMutex;
std::unordered_map<Il2CppObject*, TrackedLabelInfo> g_trackedLabels;

thread_local LastConstTextEval t_lastConstText;
struct FormatScope { int32_t id; bool translated; };
thread_local FormatScope* t_format = nullptr;
struct SetTextScope {
    Il2CppObject* target = nullptr;
    bool translated = false;
};
thread_local SetTextScope* t_setTextScope = nullptr;
const MethodInfo* formatString = nullptr;
thread_local bool t_inPartsEquipSetInfo = false;
thread_local bool t_alertCalledInSetInfo = false;
thread_local bool t_alertWasActive = false;
thread_local Il2CppObject* t_currentPartsEquip = nullptr;

bool IsStoryLabel(void* ptr) {
    if (!ptr) return false;
    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    return g_storyLabels.find(ptr) != g_storyLabels.end();
}

std::string ComputeHierarchyPath(Il2CppObject* component) {
    if (!component || !p_Component_get_transform || !p_Transform_get_parent || !p_Object_get_name) {
        return "";
    }
    if (!metadata::IsUnityObjectAlive(component)) return "";

    Il2CppObject* trans = p_Component_get_transform(component, nullptr);
    if (!trans) return "";

    std::vector<std::string> segments;
    segments.reserve(16);

    for (int depth = 0; trans && depth < 32; ++depth) {
        if (!metadata::IsUnityObjectAlive(trans)) break;
        Il2CppString* nameStr = p_Object_get_name(trans, nullptr);
        if (nameStr && nameStr->length > 0) {
            std::string seg = text::NormalizeHierarchyNodeName(api::StringToUtf8(nameStr));
            if (!seg.empty()) segments.push_back(std::move(seg));
        }
        trans = p_Transform_get_parent(trans, nullptr);
    }

    if (segments.empty()) return "";
    std::string fullPath;
    for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
        if (!fullPath.empty()) fullPath.push_back('/');
        fullPath += *it;
    }
    return fullPath;
}

bool IsDetailRow(std::string_view path) {
    return path.find("PartsMonsterDetailTextPlate/") != path.npos &&
           path.size() >= 12 && path.substr(path.size() - 12) == "/DetailLabel";
}

bool ReadCustomLabelTextId(Il2CppObject* obj, int32_t& outCurId) {
    const auto& L = metadata::Layout();
    outCurId = 0;
    if (!obj || !L.customUILabelClass || !api::il2cpp_object_get_class) return false;
    if (api::il2cpp_object_get_class(obj) != L.customUILabelClass) return false;

    constexpr int32_t kTextId_NONE = 1672466659;
    constexpr int32_t kTextId_NONE_LABEL = 1717165195;

    if (L.customLabel_curTextId) {
        int32_t cid = *L.customLabel_curTextId.Ptr<int32_t>(obj);
        if (cid != 0 && cid != kTextId_NONE && cid != kTextId_NONE_LABEL) {
            outCurId = cid;
            return true;
        }
    }
    if (L.customLabel_strTextId) {
        Il2CppString* sid = *L.customLabel_strTextId.Ptr<Il2CppString*>(obj);
        if (sid && sid->length > 0) {
            const std::string name = api::StringToUtf8(sid);
            if (!name.empty() && name != "NONE" && name != "NONE_LABEL") {
                return true;
            }
        }
    }
    return false;
}

void CaptureLayout(Il2CppObject* lbl, LabelLayoutSnapshot& out) {
    const auto& L = metadata::Layout();
    if (!lbl || out.valid) return;
    if (L.uiLabel_fontSize)         out.fontSize = *L.uiLabel_fontSize.Ptr<int32_t>(lbl);
    if (L.uiLabel_alignment)        out.alignment = *L.uiLabel_alignment.Ptr<int32_t>(lbl);
    if (L.uiLabel_maxLineCount)     out.maxLineCount = *L.uiLabel_maxLineCount.Ptr<int32_t>(lbl);
    if (L.uiLabel_overflow)         out.overflow = *L.uiLabel_overflow.Ptr<int32_t>(lbl);
    if (L.uiLabel_spacingX)         out.spacingX = *L.uiLabel_spacingX.Ptr<int32_t>(lbl);
    if (L.uiLabel_spacingY)         out.spacingY = *L.uiLabel_spacingY.Ptr<int32_t>(lbl);
    if (L.uiLabel_overflowEllipsis) out.overflowEllipsis = *L.uiLabel_overflowEllipsis.Ptr<bool>(lbl);
    if (L.uiWidget_width)           out.width = *L.uiWidget_width.Ptr<int32_t>(lbl);
    if (L.uiWidget_height)          out.height = *L.uiWidget_height.Ptr<int32_t>(lbl);
    out.rawSize = out.fontSize;
    if (floatX) out.fractionalX = *floatX.Ptr<float>(lbl);
    if (floatY) out.fractionalY = *floatY.Ptr<float>(lbl);
    auto bitmap = L.uiLabel_bitmapFont ? *L.uiLabel_bitmapFont.Ptr<void*>(lbl) : nullptr;
    if (out.fontSize <= 0 && metadata::IsUnityObjectAlive(bitmap) && L.uiFont_dynamicFontSize)
        out.fontSize = *L.uiFont_dynamicFontSize.Ptr<int32_t>(bitmap);
    if (out.fontSize <= 0) out.fontSize = 24;
    out.valid = true;
}

void SetLabelPosition(Il2CppObject* transform, Vector3 pos, bool monsterRow) {
    if (monsterRow && rowSetPosition && api::il2cpp_runtime_invoke) {
        void* args[] = {&pos};
        Il2CppObject* error = nullptr;
        api::il2cpp_runtime_invoke(rowSetPosition, transform, args, &error);
        if (!error) return;
        log::Warn("[Monster] invoke_failed=Transform.set_localPosition");
    }
    p_Transform_set_localPosition(transform, pos, nullptr);
}

void RestoreLayout(Il2CppObject* lbl, TrackedLabelInfo& info) {
    if (!info.cachedPtr || info.cachedPtr != metadata::GetUnityCachedPtr(lbl)) return;
    const auto& L = metadata::Layout();
    if (info.clearedAnnotations) {
        if (L.uiLabel_isRuby) *L.uiLabel_isRuby.Ptr<bool>(lbl) = info.origIsRuby;
        if (L.uiLabel_isDot) *L.uiLabel_isDot.Ptr<bool>(lbl) = info.origIsDot;
        info.clearedAnnotations = false;
    }
    if (!info.hasAppliedSettings || !info.origLayout.valid) return;
    const auto& o = info.origLayout;

    if (L.uiLabel_fontSize)         *L.uiLabel_fontSize.Ptr<int32_t>(lbl) = o.rawSize;
    if (L.uiLabel_alignment)        *L.uiLabel_alignment.Ptr<int32_t>(lbl) = o.alignment;
    if (L.uiLabel_maxLineCount)     *L.uiLabel_maxLineCount.Ptr<int32_t>(lbl) = o.maxLineCount;
    if (L.uiLabel_overflow)         *L.uiLabel_overflow.Ptr<int32_t>(lbl) = o.overflow;
    if (L.uiLabel_spacingX)         *L.uiLabel_spacingX.Ptr<int32_t>(lbl) = o.spacingX;
    if (L.uiLabel_spacingY)         *L.uiLabel_spacingY.Ptr<int32_t>(lbl) = o.spacingY;
    if (L.uiLabel_overflowEllipsis) *L.uiLabel_overflowEllipsis.Ptr<bool>(lbl) = o.overflowEllipsis;
    if (L.uiWidget_width)           *L.uiWidget_width.Ptr<int32_t>(lbl) = o.width;
    if (L.uiWidget_height)          *L.uiWidget_height.Ptr<int32_t>(lbl) = o.height;
    if (floatX) *floatX.Ptr<float>(lbl) = o.fractionalX;
    if (floatY) *floatY.Ptr<float>(lbl) = o.fractionalY;
    if (o.fonts) o.fonts->restore(lbl);
    if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;

    if (info.hasAppliedOffset && info.hasOrigLocalPos && p_Component_get_transform && p_Transform_set_localPosition) {
        if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
            auto pos = info.origLocalPos;
            if (info.monster && p_Transform_get_localPosition)
                pos.x = p_Transform_get_localPosition(trans, nullptr).x;
            SetLabelPosition(trans, pos, info.monster.has_value());
        }
        info.hasAppliedOffset = false;
    }
    info.hasAppliedSettings = false;
}

void ApplyFontToLabel(Il2CppObject* lbl, void* customFont, bool& dirty, LabelLayoutSnapshot* snapshot = nullptr) {
    const auto& L = metadata::Layout();
    if (!metadata::IsUnityObjectAlive(lbl) || !metadata::IsUnityObjectAlive(customFont) ||
        !api::il2cpp_gc_wbarrier_set_field || !L.uiLabel_trueTypeFont || !L.uiLabel_bitmapFont) return;
    bool custom = lbl->klass == L.customUILabelClass;
    if (snapshot && !snapshot->fonts) {
        if (!api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free || !api::il2cpp_gchandle_get_target) return;
        auto refs = std::make_unique<FontRefs>();
        if (!refs->bitmap.capture(lbl, L.uiLabel_bitmapFont) ||
            !refs->direct.capture(lbl, L.uiLabel_trueTypeFont) ||
            !refs->material.capture(lbl, L.uiLabel_material) ||
            (custom && (!refs->custom.capture(lbl, L.customLabel_trueTypeFont) ||
                        !refs->dynamic.capture(lbl, L.customLabel_dynamicFont)))) return;
        snapshot->fonts = std::move(refs);
    }
    auto assign = [&](FieldOffset field, void* obj) {
        if (!field || *field.Ptr<void*>(lbl) == obj) return;
        api::il2cpp_gc_wbarrier_set_field(lbl, field.Ptr<void*>(lbl), obj);
        dirty = true;
    };
    auto material = unity::fonts::GetFontMaterial(customFont);
    if (!metadata::IsUnityObjectAlive(lbl) || !metadata::IsUnityObjectAlive(customFont)) return;
    assign(L.uiLabel_trueTypeFont, customFont);
    assign(L.uiLabel_bitmapFont, nullptr);
    assign(L.uiLabel_material, metadata::IsUnityObjectAlive(material) ? material : nullptr);
    if (custom) {
        assign(L.customLabel_trueTypeFont, customFont);
        assign(L.customLabel_dynamicFont, customFont);
    }
}

void ApplyTextSettingsToLabel(Il2CppObject* lbl, TrackedLabelInfo& info, bool isTranslated) {
    if (!metadata::IsUnityObjectAlive(lbl) || metadata::GetUnityCachedPtr(lbl) != info.cachedPtr) return;
    CaptureLayout(lbl, info.origLayout);
    if (!info.origLayout.valid) return;

    if (!isTranslated) {
        RestoreLayout(lbl, info);
        return;
    }

    const auto cfg = config::Snapshot();
    const auto& L = metadata::Layout();
    data::TextSetting setting;
    bool hasSetting = false;
    if (info.monster) {
        setting = info.monster->setting;
        hasSetting = true;
    } else if (cfg.enable_text_settings) {
        hasSetting = data::TranslationStore::Instance().GetTextSetting(info.hierarchyPath, setting);
    }

    bool dirty = false;

    if (cfg.enable_custom_font && (!info.monster || !info.monster->stockFont)) {
        void* font = (hasSetting && !setting.font.empty())
            ? unity::fonts::GetFont(setting.font)
            : unity::fonts::GetDefaultFont();
        if (font && info.lastAppliedText.find(u8"►") != std::string::npos &&
            unity::fonts::Glyph(font, u'►') != 1) font = nullptr;
        if (font) ApplyFontToLabel(lbl, font, dirty, &info.origLayout);
        else if (info.origLayout.fonts) RestoreLayout(lbl, info);
    }

    if (hasSetting) {
        if (L.uiLabel_fontSize && (setting.hasFontSize || setting.hasFontSizeDelta ||
            (setting.hasFontSizeScale && setting.fontSizeScale != 1.0f))) {
            auto newSize = setting.EffectiveSize(info.origLayout.fontSize);
            if (*L.uiLabel_fontSize.Ptr<int32_t>(lbl) != newSize) {
                *L.uiLabel_fontSize.Ptr<int32_t>(lbl) = newSize;
                dirty = true;
            }
        }
        if (setting.hasOverflow && L.uiLabel_overflow && *L.uiLabel_overflow.Ptr<int32_t>(lbl) != setting.overflow) {
            *L.uiLabel_overflow.Ptr<int32_t>(lbl) = setting.overflow;
            dirty = true;
        }
        if (setting.hasMaxLines && L.uiLabel_maxLineCount && *L.uiLabel_maxLineCount.Ptr<int32_t>(lbl) != setting.maxLines) {
            *L.uiLabel_maxLineCount.Ptr<int32_t>(lbl) = setting.maxLines;
            dirty = true;
        }
        if (setting.hasAlignment && L.uiLabel_alignment && *L.uiLabel_alignment.Ptr<int32_t>(lbl) != setting.alignment) {
            *L.uiLabel_alignment.Ptr<int32_t>(lbl) = setting.alignment;
            dirty = true;
        }
        if (L.uiWidget_width) {
            if (setting.hasWidth && *L.uiWidget_width.Ptr<int32_t>(lbl) != setting.width) {
                *L.uiWidget_width.Ptr<int32_t>(lbl) = setting.width;
                dirty = true;
            } else if (setting.hasWidthScale) {
                int32_t scaledW = static_cast<int32_t>(info.origLayout.width * setting.widthScale);
                if (*L.uiWidget_width.Ptr<int32_t>(lbl) != scaledW) {
                    *L.uiWidget_width.Ptr<int32_t>(lbl) = scaledW;
                    dirty = true;
                }
            }
        }
        if (L.uiWidget_height) {
            if (setting.hasHeight && *L.uiWidget_height.Ptr<int32_t>(lbl) != setting.height) {
                *L.uiWidget_height.Ptr<int32_t>(lbl) = setting.height;
                dirty = true;
            } else if (setting.hasHeightScale) {
                int32_t scaledH = static_cast<int32_t>(info.origLayout.height * setting.heightScale);
                if (*L.uiWidget_height.Ptr<int32_t>(lbl) != scaledH) {
                    *L.uiWidget_height.Ptr<int32_t>(lbl) = scaledH;
                    dirty = true;
                }
            }
        }
        if (setting.hasSpacingX && L.uiLabel_spacingX && *L.uiLabel_spacingX.Ptr<int32_t>(lbl) != setting.spacingX) {
            *L.uiLabel_spacingX.Ptr<int32_t>(lbl) = setting.spacingX;
            dirty = true;
        }
        if (setting.hasSpacingY && L.uiLabel_spacingY && *L.uiLabel_spacingY.Ptr<int32_t>(lbl) != setting.spacingY) {
            *L.uiLabel_spacingY.Ptr<int32_t>(lbl) = setting.spacingY;
            dirty = true;
        }
        if (useFloat && *useFloat.Ptr<bool>(lbl)) {
            auto spacing = [&](FieldOffset field, bool specified, int value) {
                if (specified && field && *field.Ptr<float>(lbl) != value) {
                    *field.Ptr<float>(lbl) = static_cast<float>(value);
                    dirty = true;
                }
            };
            spacing(floatX, setting.hasSpacingX, setting.spacingX);
            spacing(floatY, setting.hasSpacingY, setting.spacingY);
        }
        if (setting.hasEllipsis && L.uiLabel_overflowEllipsis && *L.uiLabel_overflowEllipsis.Ptr<bool>(lbl) != setting.ellipsis) {
            *L.uiLabel_overflowEllipsis.Ptr<bool>(lbl) = setting.ellipsis;
            dirty = true;
        }

        if ((setting.hasOffsetX || setting.hasOffsetY) &&
            p_Component_get_transform && p_Transform_get_localPosition && p_Transform_set_localPosition) {
            if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
                if (!info.hasOrigLocalPos) {
                    info.origLocalPos = p_Transform_get_localPosition(trans, nullptr);
                    info.hasOrigLocalPos = true;
                }
                Vector3 pos = info.origLocalPos;
                if (setting.hasOffsetX) pos.x += setting.offsetX;
                if (setting.hasOffsetY) pos.y += setting.offsetY;
                auto current = p_Transform_get_localPosition(trans, nullptr);
                if (info.monster) pos.x = current.x;
                if (current.x != pos.x || current.y != pos.y) {
                    SetLabelPosition(trans, pos, info.monster.has_value());
                    if (info.monster) dirty = true;
                }
                info.hasAppliedOffset = true;
            }
        }
    }

    if (dirty && L.uiLabel_shouldBeProcessed) {
        *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;
    }
    info.hasAppliedSettings = info.hasAppliedSettings || dirty || info.hasAppliedOffset ||
                              info.monster.has_value() || setting.hasFontSize ||
                              setting.hasFontSizeScale || setting.hasFontSizeDelta;
}

void ApplyStoryLabelSettings(Il2CppObject* lbl, const char* settingTag) {
    const auto cfg = config::Snapshot();
    const auto& L = metadata::Layout();
    data::TextSetting setting;
    const bool hasSetting = cfg.enable_text_settings &&
                            data::TranslationStore::Instance().GetTextSetting(settingTag, setting);
    if (!hasSetting && !cfg.enable_custom_font) return;

    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    StoryLabelState& state = g_storyLabelStates[lbl];
    auto ptr = metadata::GetUnityCachedPtr(lbl);
    if (!ptr) return;
    if (state.cachedPtr != ptr) {
        state = {};
        state.cachedPtr = ptr;
    }
    if (!state.initialized) {
        if (L.uiLabel_fontSize) state.origFontSize = *L.uiLabel_fontSize.Ptr<int32_t>(lbl);
        if (p_Component_get_transform && p_Transform_get_localPosition) {
            if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
                state.origLocalPos = p_Transform_get_localPosition(trans, nullptr);
                state.hasOrigLocalPos = true;
            }
        }
        state.initialized = true;
    }

    bool dirty = false;
    if (hasSetting) {
        if (L.uiLabel_fontSize && state.origFontSize > 0) {
            auto newSize = setting.EffectiveSize(state.origFontSize);
            *L.uiLabel_fontSize.Ptr<int32_t>(lbl) = newSize;
            dirty = true;
        }
        if (setting.hasSpacingY && L.uiLabel_spacingY) {
            *L.uiLabel_spacingY.Ptr<int32_t>(lbl) = setting.spacingY;
            dirty = true;
        }
        if (state.hasOrigLocalPos && (setting.hasOffsetX || setting.hasOffsetY) &&
            p_Component_get_transform && p_Transform_set_localPosition) {
            if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
                Vector3 pos = state.origLocalPos;
                if (setting.hasOffsetX) pos.x += setting.offsetX;
                if (setting.hasOffsetY) pos.y += setting.offsetY;
                p_Transform_set_localPosition(trans, pos, nullptr);
            }
        }
    }

    if (cfg.enable_custom_font) {
        void* font = (hasSetting && !setting.font.empty())
            ? unity::fonts::GetFont(setting.font)
            : unity::fonts::GetDefaultFont();
        auto text = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(lbl) : nullptr;
        if (font && text && api::StringToUtf8(text).find(u8"►") != std::string::npos &&
            unity::fonts::Glyph(font, u'►') != 1) font = nullptr;
        if (font) ApplyFontToLabel(lbl, font, dirty, &state.snapshot);
        else if (state.snapshot.fonts) {
            state.snapshot.fonts->restore(lbl);
            state.snapshot.fonts.reset();
            dirty = true;
        }
    }

    if (dirty && L.uiLabel_shouldBeProcessed) {
        *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;
    }
}

Il2CppString* EvaluateLabelText(Il2CppObject* self, Il2CppString* inValue, bool isFromSetText) {
    if (!self || !inValue || inValue->length <= 0 || IsStoryLabel(self)) {
        return nullptr;
    }

    void* cachedPtr = metadata::GetUnityCachedPtr(self);
    if (!cachedPtr) return nullptr;

    const std::string currentStr = api::StringToUtf8(inValue);
    if (currentStr.empty()) return nullptr;

    auto& store = data::TranslationStore::Instance();
    const auto cfg = config::Snapshot();
    const auto& L = metadata::Layout();

    const bool matchedLastConstText = (isFromSetText && inValue == t_lastConstText.returnedPtr);
    const bool provenByConstText = matchedLastConstText && t_lastConstText.wasTranslated;
    const bool provenBySetText =
        isFromSetText && t_setTextScope && t_setTextScope->target == self && t_setTextScope->translated;
    if (provenBySetText) {
        store.RecordTranslatedOutput(currentStr);
    }
    const bool provenByHash = provenBySetText || store.WasTranslatedOutput(currentStr);

    std::string hierarchyPath;
    int32_t constTextId = 0;
    bool hasCustomTextId = false;
    bool hasLiveCustomTextId = false;
    bool isKnownLabelOutput = false;

    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end() && it->second.cachedPtr != cachedPtr) {
            g_trackedLabels.erase(it);
            it = g_trackedLabels.end();
        }

        if (it == g_trackedLabels.end()) {
            if (g_trackedLabels.size() >= kMaxTrackedLabels) {
                return nullptr;
            }
            TrackedLabelInfo info;
            info.cachedPtr = cachedPtr;
            info.hasCustomTextId = ReadCustomLabelTextId(self, info.constTextId);
            hasLiveCustomTextId = info.hasCustomTextId;
            it = g_trackedLabels.emplace(self, std::move(info)).first;
        } else {
            int32_t cid = 0;
            if (ReadCustomLabelTextId(self, cid)) {
                it->second.hasCustomTextId = true;
                hasLiveCustomTextId = true;
                if (cid != 0) it->second.constTextId = cid;
            }
        }

        TrackedLabelInfo& info = it->second;
        if (matchedLastConstText && t_lastConstText.textId != 0) {
            info.hasCustomTextId = true;
            // Never persist a ConstText.Format template ID onto the label; future
            // updates would otherwise overwrite formatted values with raw `{0}` templates.
            if (!t_lastConstText.isFormatted) {
                info.constTextId = t_lastConstText.textId;
            }
        }
        if (info.monster) {
            if (currentStr == info.lastAppliedText && modules::Builtins().MonsterStatus() == modules::Health::Ready) {
                ApplyTextSettingsToLabel(self, info, true);
                return nullptr;
            }
            RestoreLayout(self, info);
            info.monster.reset();
            info.lastAppliedText.clear();
        }
        if (info.hierarchyPath.empty() || isFromSetText) {
            auto path = ComputeHierarchyPath(self);
            if (info.hierarchyPath != path) {
                RestoreLayout(self, info);
                info.hierarchyPath = std::move(path);
            }
        }

        // Native rows (including the measurement pass and unmatched JP blocks)
        // must not inherit a global font, resize or translation from another label.
        if (IsDetailRow(info.hierarchyPath)) {
            RestoreLayout(self, info);
            info.lastAppliedText.clear();
            return nullptr;
        }

        isKnownLabelOutput = (!info.lastAppliedText.empty() && currentStr == info.lastAppliedText);
        hierarchyPath = info.hierarchyPath;
        constTextId = info.constTextId;
        hasCustomTextId = info.hasCustomTextId;
    }

    // 1. Provenance-first styling check (CJK-safe: works for Hanzi, Hangul, Cyrillic, Thai, Latin).
    if (provenByConstText || provenBySetText || provenByHash || isKnownLabelOutput) {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end()) {
            it->second.lastAppliedText = currentStr;
            ApplyTextSettingsToLabel(self, it->second, true);
        }
        return nullptr;
    }

    // 2. Translation lookup (guard every UI sink against introducing unformatted placeholders).
    std::string targetText;
    bool shouldTranslate = false;
    const bool hasJp = utf::ContainsJapanese(currentStr);
    auto acceptCandidate = [&](const std::string& candidate) -> bool {
        return !candidate.empty() && !text::HasIntroducedPlaceholder(currentStr, candidate);
    };

    if (cfg.enable_ui_translation) {
        std::string cand;
        if (store.TranslateUIPath(hierarchyPath, currentStr, cand) &&
            acceptCandidate(cand)) {
            targetText = std::move(cand);
            shouldTranslate = true;
        } else if (hasJp && constTextId != 0 && store.TranslateConstText(constTextId, cand) &&
                   acceptCandidate(cand)) {
            targetText = std::move(cand);
            shouldTranslate = true;
        } else if (hasJp && cfg.ui_regex && modules::Builtins().Regex().Translate(currentStr,cand) &&
                   acceptCandidate(cand)) {
            targetText = std::move(cand);
            shouldTranslate = true;
        } else if (hasJp && cfg.enable_story_translation && story::AllowUiFallback() &&
                   store.TranslateStoryFallback(currentStr, cand) && acceptCandidate(cand)) {
            targetText = std::move(cand);
            shouldTranslate = true;
        }
    }

    if (shouldTranslate && !targetText.empty()) {
        auto translated = targetText != currentStr ? api::Utf8ToString(targetText) : inValue;
        if (!translated || !metadata::IsUnityObjectAlive(self) ||
            metadata::GetUnityCachedPtr(self) != cachedPtr) return nullptr;
        store.RecordTranslatedOutput(targetText);
        {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            auto it = g_trackedLabels.find(self);
            if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
                auto& info = it->second;
                info.lastAppliedText = targetText;
                ApplyTextSettingsToLabel(self, info, true);
                if (translated != inValue && metadata::GetUnityCachedPtr(self) == cachedPtr) {
                    if (!info.clearedAnnotations) {
                        if (L.uiLabel_isRuby) info.origIsRuby = *L.uiLabel_isRuby.Ptr<bool>(self);
                        if (L.uiLabel_isDot) info.origIsDot = *L.uiLabel_isDot.Ptr<bool>(self);
                        info.clearedAnnotations = true;
                    }
                    if (L.uiLabel_isRuby) *L.uiLabel_isRuby.Ptr<bool>(self) = false;
                    if (L.uiLabel_isDot) *L.uiLabel_isDot.Ptr<bool>(self) = false;
                }
            }
        }
        return translated == inValue ? nullptr : translated;
    }

    // 3. Optional missing-string dump (strictly skipped for provenance-verified translations).
    if (cfg.dump_missing_strings && hasJp && !hierarchyPath.empty() && !hasCustomTextId && constTextId == 0) {
        store.QueueDumpUIPath(hierarchyPath, currentStr);
    }

    // 4. Untranslated label: keep stock JP font and original layout untouched.
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end()) {
            ApplyTextSettingsToLabel(self, it->second, false);
            if (isFromSetText && !it->second.lastAppliedText.empty() && currentStr != it->second.lastAppliedText) {
                it->second.lastAppliedText.clear();
            }
            if (isFromSetText && !hasLiveCustomTextId && it->second.constTextId != 0 &&
                currentStr != it->second.lastAppliedText) {
                it->second.constTextId = 0;
            }
        }
    }
    return nullptr;
}

void Hook_UIPanel_LateUpdate(Il2CppObject* self, const void* method) {
    texture::Tick();
    monster::PanelTick();
    metadata::TickVersion();
    graphics::MaintainMenuFps();
    if (o_UIPanel_LateUpdate) o_UIPanel_LateUpdate(self, method);
}

void Hook_UILabel_OnDisable(Il2CppObject* self, const void* method) {
    BindMonsterRow(self, {}, nullptr);
    if (o_UILabel_OnDisable) o_UILabel_OnDisable(self, method);
}

void Hook_UILabel_ProcessText2(Il2CppObject* self, bool legacyMode, bool full, const void* method) {
    const auto& L = metadata::Layout();
    if (metadata::IsUnityObjectAlive(self)) {
        if (IsStoryLabel(self)) {
            if (self == g_storyTextLabel) ApplyStoryLabelSettings(self, "story_dialogue");
            else if (self == g_storyNameLabel) ApplyStoryLabelSettings(self, "story_name");
        } else if (L.uiLabel_text) {
            Il2CppString* curText = *L.uiLabel_text.Ptr<Il2CppString*>(self);
            if (curText && curText->length > 0) {
                if (Il2CppString* newText = EvaluateLabelText(self, curText, false)) {
                    if (api::il2cpp_gc_wbarrier_set_field)
                        api::il2cpp_gc_wbarrier_set_field(self, L.uiLabel_text.Ptr<void*>(self), newText);
                }
            }
        }
    }
    if (!o_UILabel_ProcessText2) return;
    auto cached = metadata::GetUnityCachedPtr(self);
    auto size = [&] { return cached && L.uiLabel_fontSize ? *L.uiLabel_fontSize.Ptr<int32_t>(self) : 0; };
    auto font = [&] { return cached && L.uiLabel_trueTypeFont ? *L.uiLabel_trueTypeFont.Ptr<void*>(self) : nullptr; };
    auto beforeSize = size();
    auto beforeFont = font();
    o_UILabel_ProcessText2(self, legacyMode, full, method);
    // Some CustomUILabel paths restore prefab fields during processing. Only
    // reassert the active binding on actual drift, without recursing ProcessText.
    if (!cached || cached != metadata::GetUnityCachedPtr(self) || !L.uiLabel_text) return;
    std::lock_guard<std::mutex> lock(g_trackedMutex);
    auto it = g_trackedLabels.find(self);
    if (it == g_trackedLabels.end() || it->second.cachedPtr != cached || !it->second.hasAppliedSettings) return;
    // Plate processing can reset width or position without changing the font.
    if (!it->second.monster && beforeSize == size() && beforeFont == font()) return;
    auto current = *L.uiLabel_text.Ptr<Il2CppString*>(self);
    if (current && it->second.lastAppliedText == api::StringToUtf8(current))
        ApplyTextSettingsToLabel(self, it->second, true);
}

void Hook_UILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (!metadata::IsUnityObjectAlive(self) || IsStoryLabel(self)) {
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
    Il2CppString* curText = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(self) : nullptr;
    if (!value || value->length <= 0) BindMonsterRow(self, {}, nullptr);
    else {
        if (Il2CppString* newText = EvaluateLabelText(self, value, true)) {
            value = newText;
        }
    }
    if (curText && value && api::StringsEqual(curText, value)) return;
    if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
}

void Hook_CustomUILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (!metadata::IsUnityObjectAlive(self) || IsStoryLabel(self)) {
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
    Il2CppString* curText = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(self) : nullptr;
    if (!value || value->length <= 0) BindMonsterRow(self, {}, nullptr);
    else {
        if (Il2CppString* newText = EvaluateLabelText(self, value, true)) {
            value = newText;
        }
    }
    if (curText && value && api::StringsEqual(curText, value)) return;
    if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
}

void Hook_CustomUILabel_SetText(Il2CppObject* self, Il2CppString* str, void* args, const void* method) {
    if (metadata::IsUnityObjectAlive(self) && args && str && str->length > 0 && !IsStoryLabel(self)) {
        auto& store = data::TranslationStore::Instance();
        const std::string strUtf8 = api::StringToUtf8(str);
        bool isTranslatedTemplate =
            (str == t_lastConstText.returnedPtr && t_lastConstText.wasTranslated) ||
            (!strUtf8.empty() && store.WasTranslatedOutput(strUtf8));

        if (!isTranslatedTemplate && !strUtf8.empty() &&
            config::Snapshot().enable_ui_translation && utf::ContainsJapanese(strUtf8)) {
            std::string candidate;
            const std::string path = ComputeHierarchyPath(self);
            if (IsDetailRow(path)) {
                if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(self, str, args, method);
                return;
            }
            bool found = store.TranslateUIPath(path, strUtf8, candidate);
            if (!found) {
                int32_t cid = 0;
                if (ReadCustomLabelTextId(self, cid) && cid != 0) {
                    found = store.TranslateConstText(cid, candidate);
                }
            }
            if (found && !candidate.empty() && candidate != strUtf8 &&
                text::PlaceholderParityOk(strUtf8, candidate) &&
                text::HasBalancedFormatBraces(candidate)) {
                if (Il2CppString* trTemplate = api::Utf8ToString(candidate)) {
                    store.RecordTranslatedOutput(candidate);
                    str = trTemplate;
                    isTranslatedTemplate = true;
                }
            }
        }

        SetTextScope scope{self, isTranslatedTemplate};
        struct ScopeGuard {
            SetTextScope* prev;
            explicit ScopeGuard(SetTextScope* next) : prev(t_setTextScope) { t_setTextScope = next; }
            ~ScopeGuard() { t_setTextScope = prev; }
        } guard(&scope);
        const auto ptr = metadata::GetUnityCachedPtr(self);
        if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(self, str, args, method);
        // IL2CPP may inline the final setter. Record the formatted value too.
        const auto field = metadata::Layout().uiLabel_text;
        if (isTranslatedTemplate && ptr && ptr == metadata::GetUnityCachedPtr(self) && field) {
            auto rendered = *field.Ptr<Il2CppString*>(self);
            if (rendered && rendered->length > 0) EvaluateLabelText(self, rendered, true);
        }
        return;
    }

    if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(self, str, args, method);
}

void Hook_UIText_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (self && value && value->length > 0) {
        const auto cfg = config::Snapshot();
        auto& store = data::TranslationStore::Instance();
        const std::string orig = api::StringToUtf8(value);
        if (!orig.empty() && !store.WasTranslatedOutput(orig) && utf::ContainsJapanese(orig)) {
            const std::string path = ComputeHierarchyPath(self);
            std::string translated;
            if (cfg.enable_ui_translation &&
                (store.TranslateUIPath(path, orig, translated) ||
                 (cfg.ui_regex && modules::Builtins().Regex().Translate(orig, translated)) ||
                 (cfg.enable_story_translation && story::AllowUiFallback() && store.TranslateStoryFallback(orig, translated))) &&
                !text::HasIntroducedPlaceholder(orig, translated)) {
                store.RecordTranslatedOutput(translated);
                if (translated != orig) {
                    if (Il2CppString* trStr = api::Utf8ToString(translated)) {
                        value = trStr;
                    }
                }
            } else if (cfg.dump_missing_strings && !path.empty()) {
                store.QueueDumpUIPath(path, orig);
            }
        }
    }
    if (o_UIText_set_text) o_UIText_set_text(self, value, method);
}

Il2CppString* Hook_ConstText_Name(int32_t textId, const void* method) {
    Il2CppString* origResult = o_ConstText_Name ? o_ConstText_Name(textId, method) : nullptr;
    const auto cfg = config::Snapshot();
    auto& store = data::TranslationStore::Instance();

    std::string origUtf8;
    if (origResult && origResult->length > 0) {
        origUtf8 = api::StringToUtf8(origResult);
    }

    if (cfg.enable_ui_translation) {
        std::string translated;
        if (store.TranslateConstText(textId, translated)) {
            if (Il2CppString* trStr = api::Utf8ToString(translated)) {
                if (t_format && t_format->id == textId) t_format->translated = true;
                store.RecordTranslatedOutput(translated);
                t_lastConstText = {trStr, origUtf8, textId, true, false};
                return trStr;
            }
        }
    }

    if (cfg.dump_missing_strings && !origUtf8.empty() && utf::ContainsJapanese(origUtf8)) {
        store.QueueDumpConstText(textId, origUtf8);
    }

    t_lastConstText = {origResult, origUtf8, textId, false, false};
    return origResult;
}

Il2CppString* Hook_ConstText_Format(int32_t textId, void* args, const void* method) {
    auto& store = data::TranslationStore::Instance();
    FormatScope scope{textId, false};
    auto parent = t_format;
    t_format = &scope;
    auto result = o_ConstText_Format(textId, args, method);
    t_format = parent;
    std::string translated;
    if (!scope.translated && args && result && formatString && api::il2cpp_runtime_invoke &&
        config::Snapshot().enable_ui_translation && store.TranslateConstText(textId, translated) &&
        text::HasBalancedFormatBraces(translated)) {
        if (auto pattern = api::Utf8ToString(translated)) {
            void* argv[] = {pattern, args};
            Il2CppObject* error = nullptr;
            auto formatted = api::il2cpp_runtime_invoke(formatString, nullptr, argv, &error);
            if (!error && formatted) {
                result = reinterpret_cast<Il2CppString*>(formatted);
                scope.translated = true;
            }
        }
    }
    const bool success = result && scope.translated;
    if (success) store.RecordTranslatedOutput(api::StringToUtf8(result));
    t_lastConstText = {result, "", success ? textId : 0, success, true};
    return result;
}

void Hook_PartsEquip_setInfo(Il2CppObject* self, const void* method) {
    const auto& L = metadata::Layout();
    if (!self || !L.equipDetail_alertTable) {
        if (o_PartsEquip_setInfo) o_PartsEquip_setInfo(self, method);
        return;
    }

    Il2CppObject* alertTable = *L.equipDetail_alertTable.Ptr<Il2CppObject*>(self);
    Il2CppObject* alertGo = (alertTable && p_Component_get_gameObject) ? p_Component_get_gameObject(alertTable, nullptr) : nullptr;
    const bool wasActive = (alertGo && p_GameObject_get_activeSelf) ? p_GameObject_get_activeSelf(alertGo, nullptr) : false;

    t_inPartsEquipSetInfo = true;
    t_alertCalledInSetInfo = false;
    t_alertWasActive = wasActive;
    t_currentPartsEquip = self;

    if (o_PartsEquip_setInfo) o_PartsEquip_setInfo(self, method);

    if (wasActive && !t_alertCalledInSetInfo) {
        if (alertTable && o_SetActive_Mono) o_SetActive_Mono(alertTable, false, nullptr);
        else if (alertGo && o_SetActive_Go) o_SetActive_Go(alertGo, false, nullptr);
    }

    t_inPartsEquipSetInfo = false;
    t_alertCalledInSetInfo = false;
    t_alertWasActive = false;
    t_currentPartsEquip = nullptr;
}

void Hook_PartsEquip_setAlert(Il2CppObject* self, bool icon, int32_t textId, void* arg, const void* method) {
    if (t_inPartsEquipSetInfo) t_alertCalledInSetInfo = true;
    if (o_PartsEquip_setAlert) o_PartsEquip_setAlert(self, icon, textId, arg, method);
}

void Hook_SetActive_Mono(Il2CppObject* self, bool isActive, const void* method) {
    const auto& L = metadata::Layout();
    if (t_inPartsEquipSetInfo && !isActive && t_currentPartsEquip && L.equipDetail_alertTable) {
        if (self == *L.equipDetail_alertTable.Ptr<Il2CppObject*>(t_currentPartsEquip) && t_alertWasActive) {
            return;
        }
    }
    if (o_SetActive_Mono) o_SetActive_Mono(self, isActive, method);
}

void Hook_SetActive_Go(Il2CppObject* self, bool isActive, const void* method) {
    const auto& L = metadata::Layout();
    if (t_inPartsEquipSetInfo && !isActive && t_currentPartsEquip && L.equipDetail_alertTable && p_Component_get_gameObject) {
        Il2CppObject* alertTable = *L.equipDetail_alertTable.Ptr<Il2CppObject*>(t_currentPartsEquip);
        Il2CppObject* alertGo = alertTable ? p_Component_get_gameObject(alertTable, nullptr) : nullptr;
        if (self == alertGo && t_alertWasActive) {
            return;
        }
    }
    if (o_SetActive_Go) o_SetActive_Go(self, isActive, method);
}

}  // namespace

std::string HierarchyPath(void* label) {
    return ComputeHierarchyPath(static_cast<Il2CppObject*>(label));
}

bool CanPositionRows() {
    return p_Component_get_transform && p_Transform_get_localPosition && p_Transform_set_localPosition &&
           o_UILabel_ProcessText2 && o_UILabel_OnDisable;
}

bool DetailPositionValid(void* label) {
    if (!CanPositionRows() || !metadata::IsUnityObjectAlive(label)) return false;
    auto transform = p_Component_get_transform(static_cast<Il2CppObject*>(label), nullptr);
    if (!metadata::IsUnityObjectAlive(transform)) return false;
    const auto pos = p_Transform_get_localPosition(transform, nullptr);
    // 538px centered at -10 leaves 4px on the left and 24px for the scrollbar.
    return pos.x >= -11 && pos.x <= -9 && pos.y >= -1 && pos.y <= 1;
}

void BindMonsterRow(void* label, const std::string& value, const MonsterRow* style) {
    if (!label) return;
    auto lbl = static_cast<Il2CppObject*>(label);
    std::lock_guard<std::mutex> lock(g_trackedMutex);
    auto it = g_trackedLabels.find(lbl);
    if (it != g_trackedLabels.end()) {
        RestoreLayout(lbl, it->second);
        g_trackedLabels.erase(it);
    }
    if (!style || value.empty() || !metadata::IsUnityObjectAlive(lbl)) return;
    auto& info = g_trackedLabels[lbl];
    info.cachedPtr = metadata::GetUnityCachedPtr(lbl);
    info.monster = *style;
    info.lastAppliedText = value;
    ApplyTextSettingsToLabel(lbl, info, true);
}

void FinishMonsterRow(void* label, bool active) {
    auto lbl = static_cast<Il2CppObject*>(label);
    if (!metadata::IsUnityObjectAlive(lbl)) return;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(lbl);
        if (it == g_trackedLabels.end() || !it->second.monster ||
            it->second.cachedPtr != metadata::GetUnityCachedPtr(lbl)) return;
        const auto& L = metadata::Layout();
        auto text = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(lbl) : nullptr;
        if (active && text && api::StringToUtf8(text) == it->second.lastAppliedText) {
            // Reuse the original plate snapshot, never accumulate offsets.
            ApplyTextSettingsToLabel(lbl, it->second, true);
        } else {
            RestoreLayout(lbl, it->second);
            g_trackedLabels.erase(it);
        }
    }
    // Raw mWidth preserves the measured pixel width. Notify NGUI even if
    // set_text skipped equal strings. Its callbacks can re-enter ProcessText.
    if (rowMarkChanged && api::il2cpp_runtime_invoke) {
        Il2CppObject* error = nullptr;
        api::il2cpp_runtime_invoke(rowMarkChanged, lbl, nullptr, &error);
        if (error) log::Warn("[Monster] invoke_failed=UILabel.MarkAsChanged");
    }
}

void SetStoryLabels(void* textLabel, void* nameLabel) {
    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    g_storyTextLabel = textLabel;
    g_storyNameLabel = nameLabel;
    if (textLabel) g_storyLabels.insert(textLabel);
    if (nameLabel) g_storyLabels.insert(nameLabel);
}

void ClearStoryLabels() {
    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    g_storyTextLabel = nullptr;
    g_storyNameLabel = nullptr;
    g_storyLabels.clear();
    g_storyLabelStates.clear();
}

namespace {
using SearchFn = bool (*)(void*,Il2CppString*,Il2CppString*,const MethodInfo*);
SearchFn originalSearch=nullptr;
bool MatchUnit(void* self, Il2CppString* unit, Il2CppString* keyword, const MethodInfo* method) {
    if (!originalSearch) return false;
    if (originalSearch(self,unit,keyword,method)) return true;
    return self && unit && keyword && modules::Builtins().Aliases().Matches(
        api::StringToUtf8(unit),api::StringToUtf8(keyword));
}
bool BindSearch() {
    if (!api::il2cpp_method_get_param_name) return false;
    // A name alone is insufficient. Verify the predicate, owner, argument order and roles.
    for (auto ns : {"Elements",""}) {
        auto owner=api::GetClass("Assembly-CSharp.dll",ns,"UnitSearch");
        if (!owner) continue;
        auto method=api::ResolveDeclaredInstance(owner,"IsMatch","System.Boolean",
                                                  {"System.String","System.String"});
        if (!method) continue;
        auto a=api::il2cpp_method_get_param_name(method,0);
        auto b=api::il2cpp_method_get_param_name(method,1);
        if (!a || !b || std::strcmp(a,"unitName") || std::strcmp(b,"keyword")) continue;
        auto ptr=api::GetMethodPointer(method);
        if (ptr) return hook::Install(ptr,reinterpret_cast<void*>(&MatchUnit),
                                      reinterpret_cast<void**>(&originalSearch),"UnitSearch.IsMatch");
    }
    return false;
}
void LoadTextModules() {
    auto read=[](const char* file) {
        std::ifstream in(config::GetTranslationsDirectory()+"/"+file,std::ios::binary|std::ios::ate);
        if (!in || in.tellg()>8*1024*1024) return std::string{};
        in.seekg(0);
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    auto& r=modules::Builtins();
    auto cfg=config::Snapshot();
    r.Regex().enabled=cfg.ui_regex && cfg.ui_regex_valid;
    r.Aliases().enabled=cfg.unit_search_alias && cfg.unit_search_alias_valid;
    r.Regex().Load(read("ui_regex.json"));
    if (r.Aliases().Load(read("unit_aliases.json")) && r.Aliases().enabled)
        r.Aliases().bound=BindSearch();
    log::Info("[Modules] ui_regex loaded=%d alias data=%d search bound=%d",
              r.Regex().Loaded(),r.Aliases().Loaded(),r.Aliases().bound);
}
}  // namespace

bool Install() {
    LoadTextModules();
    unity::fonts::Init();
    const std::string globalFont = data::TranslationStore::Instance().GetGlobalFontName();
    if (!globalFont.empty()) {
        unity::fonts::SetDefaultFontName(globalFont);
    }

    p_Component_get_transform = reinterpret_cast<GetTransformFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform", 0));
    p_Transform_get_parent = reinterpret_cast<GetParentFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent", 0));
    p_Object_get_name = reinterpret_cast<GetNameFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0));
    p_Transform_get_localPosition = reinterpret_cast<GetLocalPositionFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition", 0));
    p_Transform_set_localPosition = reinterpret_cast<SetLocalPositionFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "set_localPosition", 1));
    p_Component_get_gameObject = reinterpret_cast<GetGameObjectFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject", 0));
    p_GameObject_get_activeSelf = reinterpret_cast<GetActiveSelfFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeSelf", 0));

    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    rowMarkChanged = api::Resolve(label, "MarkAsChanged", false, "System.Void", {});
    rowSetPosition = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Transform"),
                                  "set_localPosition", false, "System.Void", {"UnityEngine.Vector3"});
    if (!rowMarkChanged) log::Warn("[Monster] missing_method=UILabel.MarkAsChanged");
    if (!rowSetPosition) log::Warn("[Monster] using native Transform.set_localPosition");
    useFloat = metadata::TypedField(label, "mUseFloatSpacing", "System.Boolean");
    floatX = metadata::TypedField(label, "mFloatSpacingX", "System.Single");
    floatY = metadata::TypedField(label, "mFloatSpacingY", "System.Single");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "ProcessText", 2),
                  reinterpret_cast<void*>(&Hook_UILabel_ProcessText2),
                  reinterpret_cast<void**>(&o_UILabel_ProcessText2), "UILabel.ProcessText(bool,bool)");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_text", 1),
                  reinterpret_cast<void*>(&Hook_UILabel_set_text),
                  reinterpret_cast<void**>(&o_UILabel_set_text), "UILabel.set_text");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnDisable", 0),
                  reinterpret_cast<void*>(&Hook_UILabel_OnDisable),
                  reinterpret_cast<void**>(&o_UILabel_OnDisable), "UILabel.OnDisable");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "", "UIPanel", "LateUpdate", 0),
                  reinterpret_cast<void*>(&Hook_UIPanel_LateUpdate),
                  reinterpret_cast<void**>(&o_UIPanel_LateUpdate), "UIPanel.LateUpdate");
    hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "CustomUILabel", "set_text", 1),
                  reinterpret_cast<void*>(&Hook_CustomUILabel_set_text),
                  reinterpret_cast<void**>(&o_CustomUILabel_set_text), "CustomUILabel.set_text");
    hook::Install(api::GetMethodAddr("UnityEngine.UI.dll", "UnityEngine.UI", "Text", "set_text", 1),
                  reinterpret_cast<void*>(&Hook_UIText_set_text),
                  reinterpret_cast<void**>(&o_UIText_set_text), "UnityEngine.UI.Text.set_text");
    auto constants = api::GetClass("Assembly-CSharp.dll", "Elements", "ConstText");
    formatString = api::Resolve(api::GetClass("mscorlib.dll", "System", "String"), "Format",
                                true, "System.String", {"System.String", "System.Object[]"});
    hook::Install(api::GetMethodPointer(api::Resolve(constants, "Name", true, "System.String", {"Elements.eTextId"})),
                  reinterpret_cast<void*>(&Hook_ConstText_Name),
                  reinterpret_cast<void**>(&o_ConstText_Name), "ConstText.Name");
    hook::Install(api::GetMethodPointer(api::Resolve(constants, "Format", true, "System.String", {"Elements.eTextId", "System.Object[]"})),
                  reinterpret_cast<void*>(&Hook_ConstText_Format),
                  reinterpret_cast<void**>(&o_ConstText_Format), "ConstText.Format");

    const auto& L = metadata::Layout();
    if (L.customUILabelClass) {
        hook::Install(api::FindMethodAddr(L.customUILabelClass, "SetText", 2, "_str"),
                      reinterpret_cast<void*>(&Hook_CustomUILabel_SetText),
                      reinterpret_cast<void**>(&o_CustomUILabel_SetText), "CustomUILabel.SetText(string,object[])");
    }

    // Optional PartsEquipmentDetail anti-flicker hooks (only when metadata resolved alertTable).
    if (L.equipDetail_alertTable) {
        if (Il2CppClass* ext = api::GetClass("Assembly-CSharp.dll", "Elements", "ExtensionMethods");
            ext && api::il2cpp_class_get_methods && api::il2cpp_method_get_name && api::il2cpp_method_get_param_count) {
            void* iter = nullptr;
            const MethodInfo* m = nullptr;
            while ((m = api::il2cpp_class_get_methods(ext, &iter)) != nullptr) {
                const char* name = api::il2cpp_method_get_name(m);
                if (!name || std::strcmp(name, "SetActiveWithCheck") != 0) continue;
                if (api::il2cpp_method_get_param_count(m) != 2) continue;
                void* addr = api::GetMethodPointer(m);
                if (!addr) continue;
                if (!o_SetActive_Go) {
                    hook::Install(addr, reinterpret_cast<void*>(&Hook_SetActive_Go),
                                  reinterpret_cast<void**>(&o_SetActive_Go), "ExtensionMethods.SetActiveWithCheck(GO)");
                } else if (!o_SetActive_Mono) {
                    hook::Install(addr, reinterpret_cast<void*>(&Hook_SetActive_Mono),
                                  reinterpret_cast<void**>(&o_SetActive_Mono), "ExtensionMethods.SetActiveWithCheck(Mono)");
                }
            }
        }
        hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "PartsEquipmentDetail", "setInfoStatusAndUI", 0),
                      reinterpret_cast<void*>(&Hook_PartsEquip_setInfo),
                      reinterpret_cast<void**>(&o_PartsEquip_setInfo), "PartsEquipmentDetail.setInfoStatusAndUI");
        hook::Install(api::GetMethodAddr("Assembly-CSharp.dll", "Elements", "PartsEquipmentDetail", "setAlert", 3),
                      reinterpret_cast<void*>(&Hook_PartsEquip_setAlert),
                      reinterpret_cast<void**>(&o_PartsEquip_setAlert), "PartsEquipmentDetail.setAlert");
    }

    return true;
}

}  // namespace eris::hooks::ui
