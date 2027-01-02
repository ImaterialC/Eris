#include "hooks/ui_hook.h"
#include "hooks/detail_metrics.h"

#include <list>
#include "hooks/texture_hook.h"
#include "modules/registry.h"
#include "hooks/monster_probe.h"
#include "hooks/skill_detail_hook.h"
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
#include <array>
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
const MethodInfo* labelMarkChanged = nullptr;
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
    bool reset(Il2CppObject* obj = nullptr, bool weak = false) {
        auto next = obj ? (weak ? api::il2cpp_gchandle_new_weakref : api::il2cpp_gchandle_new)(obj, false) : 0;
        if (obj && !next) return false;
        if (handle) api::il2cpp_gchandle_free(handle);
        handle = next;
        return true;
    }
    Il2CppObject* get() const { return handle ? api::il2cpp_gchandle_get_target(handle) : nullptr; }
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
    bool useFloatSpacing = false;
    float fractionalX = 0, fractionalY = 0;
    int32_t rawSize = 0;
};

struct TrackedLabelInfo {
    void* cachedPtr = nullptr;
    std::string hierarchyPath;
    std::string lastAppliedText;
    const char* provenance = "stock";
    int32_t constTextId = 0;
    bool hasCustomTextId = false;
    bool origIsRuby = false;
    bool origIsDot = false;
    bool clearedAnnotations = false;
    bool hasAppliedSettings = false;
    bool settingsEnabled = false;
    bool hasAppliedOffset = false;
    bool hasOrigLocalPos = false;
    Vector3 origLocalPos{};
    void *child = nullptr, *parent = nullptr;
    float ownedY = 0;
    LabelLayoutSnapshot origLayout;
    std::optional<DetailRow> detail;
};

struct StoryLabelState {
    SavedRef owner;
    TrackedLabelInfo info;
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
thread_local int t_suppressConstTextDepth = 0;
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

// Nested setters and ProcessText may run synchronously for the same label.
// Flush once at the outer hook boundary, after all tracking locks are released.
bool MarkChanged(Il2CppObject* label) {
    if (!labelMarkChanged || !api::il2cpp_runtime_invoke || !metadata::IsUnityObjectAlive(label)) return false;
    Il2CppObject* error = nullptr;
    api::il2cpp_runtime_invoke(labelMarkChanged, label, nullptr, &error);
    if (error) {
        static std::once_flag warned;
        std::call_once(warned, [] { log::Warn("[Layout] invoke_failed=UILabel.MarkAsChanged"); });
    }
    return !error;
}

struct LayoutChange {
    static inline thread_local LayoutChange* active = nullptr;
    LayoutChange* prior = active;
    Il2CppObject* label;
    void* identity;
    bool dirty = false;
    std::vector<std::function<void()>> offsets;

    // Only value captures escape the tracking locks. Reacquire by identity
    // when saving the baseline, never keep a map reference across Unity calls.
    static void Offset(Il2CppObject* obj, std::function<void()> work) {
        for (auto p = active; p; p = p->prior) {
            if (p->label == obj) {
                p->offsets.push_back(std::move(work));
                return;
            }
        }
        work();
    }

    explicit LayoutChange(Il2CppObject* obj) : label(obj), identity(metadata::GetUnityCachedPtr(obj)) {
        active = this;
    }
    static void Request(Il2CppObject* obj) {
        for (auto p = active; p; p = p->prior) {
            if (p->label == obj) {
                p->dirty = true;
                return;
            }
        }
    }
    ~LayoutChange() {
        active = prior;
        for (auto& work : offsets) {
            if (!identity || identity != metadata::GetUnityCachedPtr(label)) return;
            work();
        }
        if (!dirty || !identity || identity != metadata::GetUnityCachedPtr(label)) return;
        for (auto p = prior; p; p = p->prior) {
            if (p->label == label) {
                p->dirty = true;
                return;
            }
        }
        LabelScope guard(label);
        MarkChanged(label);
    }
};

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

bool IsDetailRow(Il2CppObject* label, std::string_view path) {
    return skill::IsDetailLabel(label) ||
           path.find("PartsUnitSkillDetailTextPlate/") != path.npos ||
           path.find("PartsMonsterDetailTextPlate/") != path.npos;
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
    if (useFloat) out.useFloatSpacing = *useFloat.Ptr<bool>(lbl);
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
        log::Warn("[Detail] invoke_failed=Transform.set_localPosition");
        return;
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
    if (!info.hasAppliedSettings || !info.origLayout.valid) {
        info.origLayout = {};
        return;
    }
    auto& o = info.origLayout;

    if (L.uiLabel_fontSize && L.uiLabel_bitmapFont && !*L.uiLabel_bitmapFont.Ptr<void*>(lbl))
        *L.uiLabel_fontSize.Ptr<int32_t>(lbl) = o.rawSize;
    if (L.uiLabel_alignment)        *L.uiLabel_alignment.Ptr<int32_t>(lbl) = o.alignment;
    if (L.uiLabel_maxLineCount)     *L.uiLabel_maxLineCount.Ptr<int32_t>(lbl) = o.maxLineCount;
    if (L.uiLabel_overflow)         *L.uiLabel_overflow.Ptr<int32_t>(lbl) = o.overflow;
    if (L.uiLabel_spacingX)         *L.uiLabel_spacingX.Ptr<int32_t>(lbl) = o.spacingX;
    if (L.uiLabel_spacingY)         *L.uiLabel_spacingY.Ptr<int32_t>(lbl) = o.spacingY;
    if (L.uiLabel_overflowEllipsis) *L.uiLabel_overflowEllipsis.Ptr<bool>(lbl) = o.overflowEllipsis;
    if (L.uiWidget_width)           *L.uiWidget_width.Ptr<int32_t>(lbl) = o.width;
    if (L.uiWidget_height)          *L.uiWidget_height.Ptr<int32_t>(lbl) = o.height;
    if (useFloat) *useFloat.Ptr<bool>(lbl) = o.useFloatSpacing;
    if (floatX) *floatX.Ptr<float>(lbl) = o.fractionalX;
    if (floatY) *floatY.Ptr<float>(lbl) = o.fractionalY;
    if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;

    if (info.hasAppliedOffset && info.hasOrigLocalPos && p_Component_get_transform && p_Transform_set_localPosition) {
        auto pos = info.origLocalPos;
        if (!info.detail) {
            LayoutChange::Offset(lbl, [lbl, pos] {
                auto trans = p_Component_get_transform(lbl, nullptr);
                if (metadata::IsUnityObjectAlive(trans)) SetLabelPosition(trans, pos, false);
            });
        } else if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
            auto current = p_Transform_get_localPosition(trans, nullptr);
            if (metadata::GetUnityCachedPtr(trans) == info.child && info.parent &&
                metadata::GetUnityCachedPtr(p_Transform_get_parent(trans, nullptr)) == info.parent &&
                std::abs(current.y - info.ownedY) < 0.001f) {
                current.y = pos.y;
                SetLabelPosition(trans, current, true);
            }
        }
        info.hasAppliedOffset = false;
    }
    info.hasAppliedSettings = false;
    info.hasOrigLocalPos = false;
    info.origLayout = {};
    if (!info.detail) LayoutChange::Request(lbl);
}

void ApplyTextSettingsToLabel(Il2CppObject* lbl, TrackedLabelInfo& info, bool isTranslated) {
    if (!metadata::IsUnityObjectAlive(lbl) || metadata::GetUnityCachedPtr(lbl) != info.cachedPtr) return;
    if (!isTranslated) {
        RestoreLayout(lbl, info);
        return;
    }
    const auto cfg = config::Snapshot();
    if (!info.detail && info.origLayout.valid && info.settingsEnabled != cfg.enable_text_settings)
        RestoreLayout(lbl, info);
    info.settingsEnabled = cfg.enable_text_settings;
    CaptureLayout(lbl, info.origLayout);
    if (!info.origLayout.valid) return;

    const auto& L = metadata::Layout();
    data::TextSetting setting;
    bool hasSetting = false;
    if (info.detail) {
        setting = info.detail->setting;
        hasSetting = true;
    } else if (cfg.enable_text_settings) {
        hasSetting = data::TranslationStore::Instance().GetTextSetting(info.hierarchyPath, setting);
        const auto& original = info.origLayout;
        if (data::FitTranslatedLabel(setting, info.hierarchyPath, original.width, original.height,
                                     original.overflow, original.maxLineCount)) hasSetting = true;
    }

    bool dirty = false;
    if (hasSetting) {
        if (L.uiLabel_fontSize && L.uiLabel_bitmapFont && !*L.uiLabel_bitmapFont.Ptr<void*>(lbl) &&
            (setting.hasFontSize || setting.hasFontSizeDelta ||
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
            if (!info.detail) {
                const float dx = setting.hasOffsetX ? setting.offsetX : 0;
                const float dy = setting.hasOffsetY ? setting.offsetY : 0;
                LayoutChange::Offset(lbl, [lbl, identity = info.cachedPtr, path = info.hierarchyPath, dx, dy] {
                    auto trans = p_Component_get_transform(lbl, nullptr);
                    if (!metadata::IsUnityObjectAlive(trans)) return;
                    auto current = p_Transform_get_localPosition(trans, nullptr);
                    auto pos = current;
                    auto capture = [&](TrackedLabelInfo& state) {
                        if (state.cachedPtr != identity || state.hierarchyPath != path ||
                            !state.origLayout.valid || !state.hasAppliedOffset) return false;
                        if (!state.hasOrigLocalPos) state.origLocalPos = current;
                        state.hasOrigLocalPos = true;
                        pos = state.origLocalPos;
                        return true;
                    };
                    if (path == "story_dialogue" || path == "story_name") {
                        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
                        auto it = g_storyLabelStates.find(lbl);
                        if (it == g_storyLabelStates.end() || !capture(it->second.info)) return;
                    } else {
                        std::lock_guard<std::mutex> lock(g_trackedMutex);
                        auto it = g_trackedLabels.find(lbl);
                        if (it == g_trackedLabels.end() || !capture(it->second)) return;
                    }
                    pos.x += dx;
                    pos.y += dy;
                    if (current.x != pos.x || current.y != pos.y) SetLabelPosition(trans, pos, false);
                });
                info.hasAppliedOffset = true;
            } else if (auto trans = p_Component_get_transform(lbl, nullptr); metadata::IsUnityObjectAlive(trans)) {
                auto pos = p_Transform_get_localPosition(trans, nullptr);
                if (metadata::GetUnityCachedPtr(trans) == info.child && info.parent &&
                    metadata::GetUnityCachedPtr(p_Transform_get_parent(trans, nullptr)) == info.parent &&
                    std::abs(pos.y - info.origLocalPos.y) < 0.001f) {
                    info.ownedY = info.origLocalPos.y + setting.offsetY;
                    info.hasAppliedOffset = true;
                    if (pos.y != info.ownedY) {
                        pos.y = info.ownedY;
                        SetLabelPosition(trans, pos, true);
                        dirty = true;
                    }
                }
            }
        }
    }

    if (dirty && L.uiLabel_shouldBeProcessed) {
        *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;
    }
    if (dirty && !info.detail) LayoutChange::Request(lbl);
    info.hasAppliedSettings = info.hasAppliedSettings || dirty || info.hasAppliedOffset ||
                              info.detail.has_value();
}

void ApplyStoryLabelSettings(Il2CppObject* lbl, const char* settingTag) {
    const auto& l = metadata::Layout();
    auto value = l.uiLabel_text ? *l.uiLabel_text.Ptr<Il2CppString*>(lbl) : nullptr;
    auto ptr = metadata::GetUnityCachedPtr(lbl);
    if (!ptr || !api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free || !api::il2cpp_gchandle_get_target) return;
    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    auto& state = g_storyLabelStates[lbl];
    auto& info = state.info;
    if (info.cachedPtr != ptr || info.hierarchyPath != settingTag) {
        RestoreLayout(lbl, info);
        if (state.owner.handle) api::il2cpp_gchandle_free(state.owner.handle);
        state.owner.handle = api::il2cpp_gchandle_new(lbl, false);
        info = {};
        if (!state.owner.handle) return;
        info.cachedPtr = ptr;
        info.hierarchyPath = settingTag;
    }
    info.lastAppliedText = value ? api::StringToUtf8(value) : "";
    ApplyTextSettingsToLabel(lbl, info, !info.lastAppliedText.empty());
}

static bool LookupCapture(const std::string& value, std::string& translated) {
    auto& store = data::TranslationStore::Instance();
    return store.TranslateUIPath("*", value, translated) ||
           store.TranslateStoryFallback(value, translated);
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

    // Parents can change above an otherwise unchanged label or transform.
    auto path = ComputeHierarchyPath(self);
    if (IsDetailRow(self, path)) return nullptr;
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
        if (info.hierarchyPath != path) {
            bool keepLayout = false;
            if (!info.detail && info.hasAppliedSettings && info.origLayout.valid &&
                data::StripTransitionNodes(info.hierarchyPath) == data::StripTransitionNodes(path)) {
                data::TextSetting prevSetting, nextSetting;
                if (cfg.enable_text_settings) {
                    store.GetTextSetting(info.hierarchyPath, prevSetting);
                    store.GetTextSetting(path, nextSetting);
                    const auto& o = info.origLayout;
                    data::FitTranslatedLabel(prevSetting, info.hierarchyPath, o.width, o.height, o.overflow, o.maxLineCount);
                    data::FitTranslatedLabel(nextSetting, path, o.width, o.height, o.overflow, o.maxLineCount);
                }
                keepLayout = (prevSetting == nextSetting);
            }
            if (!keepLayout) {
                RestoreLayout(self, info);
                info.origLayout = {};
            }
            info.hierarchyPath = std::move(path);
            if (!hasLiveCustomTextId && !matchedLastConstText) {
                info.hasCustomTextId = false;
                info.constTextId = 0;
            }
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
            auto& source = it->second.provenance;
            if (!isKnownLabelOutput || provenByConstText || provenBySetText)
                source = provenByConstText ? "ConstText" : provenBySetText ? "SetText" :
                         provenByHash ? "hash" : "reuse";
            it->second.lastAppliedText = currentStr;
            ApplyTextSettingsToLabel(self, it->second, true);
        }
        return nullptr;
    }

    // 2. Translation lookup (guard every UI sink against introducing unformatted placeholders).
    std::string targetText;
    bool shouldTranslate = false;
    const char* source = "path";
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
            source = "const-id";
            targetText = std::move(cand);
            shouldTranslate = true;
        } else if (hasJp && cfg.ui_regex && modules::Builtins().Regex().Translate(currentStr, cand, LookupCapture) &&
                   acceptCandidate(cand)) {
            source = "regex";
            targetText = std::move(cand);
            shouldTranslate = true;
        } else if (hasJp && story::AllowUiFallback() &&
                   store.TranslateStoryFallback(currentStr, cand) && acceptCandidate(cand)) {
            source = "story";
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
                info.provenance = source;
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

    // 4. Translation misses undo layout only. Face selection is independent.
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end()) {
            it->second.provenance = "stock";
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

// These hooks run on the Unity thread. Keep weak identities in a round-robin
// queue, independent of translated layout ownership and story membership.
thread_local LabelScope* currentScope = nullptr;
thread_local std::unordered_map<Il2CppObject*, TrackedLabelInfo> committedRows;
const MethodInfo *setFace = nullptr, *frameCount = nullptr, *activeEnabled = nullptr;
FieldOffset panelWidgets;
Il2CppClass *widgetType = nullptr, *labelType = nullptr;

struct Watch {
    SavedRef owner, stock, applied;
    void* identity = nullptr;
    std::string path, text;
    unsigned generation = 0;
    bool ready = false, translated = false;
    std::list<Il2CppObject*>::iterator position;
};
thread_local std::list<Il2CppObject*> rotation;
thread_local std::unordered_map<Il2CppObject*, std::shared_ptr<Watch>> watches;

bool SameWatch(Il2CppObject* label, const Watch& w) {
    auto it = watches.find(label);
    return it != watches.end() && it->second.get() == &w && w.owner.get() == label &&
           w.identity && metadata::GetUnityCachedPtr(label) == w.identity;
}

void Forget(Il2CppObject* label) {
    auto it = watches.find(label);
    if (it == watches.end()) return;
    rotation.erase(it->second->position);
    watches.erase(it);
}

std::shared_ptr<Watch> Observe(Il2CppObject* label) {
    if (!label || !setFace || !api::il2cpp_gchandle_new_weakref || !api::il2cpp_gchandle_new ||
        !api::il2cpp_gchandle_get_target || !api::il2cpp_gchandle_free) return {};
    auto identity = metadata::GetUnityCachedPtr(label);
    if (!identity) return {};
    if (auto it = watches.find(label); it != watches.end()) {
        if (SameWatch(label, *it->second)) return it->second;
        Forget(label);
    }
    if (watches.size() >= kMaxTrackedLabels) return {};
    auto watch = std::make_shared<Watch>();
    if (!watch->owner.reset(label, true)) return {};
    watch->identity = identity;
    watch->position = rotation.insert(rotation.end(), label);
    watches.emplace(label, watch);
    return watch;
}

bool ActiveLabel(Il2CppObject* label) {
    if (!activeEnabled || !metadata::IsUnityObjectAlive(label)) return false;
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(activeEnabled, label, nullptr, &error);
    auto result = !error && box ? static_cast<uint8_t*>(api::il2cpp_object_unbox(box)) : nullptr;
    return result && *result == 1;
}

Il2CppObject* Direct(Il2CppObject* label) {
    const auto& l = metadata::Layout();
    if (!l.uiLabel_trueTypeFont || !l.uiLabel_bitmapFont || !metadata::IsUnityObjectAlive(label) ||
        *l.uiLabel_bitmapFont.Ptr<void*>(label)) return nullptr;
    auto face = *l.uiLabel_trueTypeFont.Ptr<Il2CppObject*>(label);
    return metadata::IsUnityObjectAlive(face) && face->klass == l.fontClass ? face : nullptr;
}

bool Supported(Il2CppObject* label) {
    const auto& l = metadata::Layout();
    return Direct(label) && l.uiLabel_material && !*l.uiLabel_material.Ptr<void*>(label) &&
           !(l.uiLabel_isRuby && *l.uiLabel_isRuby.Ptr<bool>(label)) &&
           !(l.uiLabel_isDot && *l.uiLabel_isDot.Ptr<bool>(label));
}

Il2CppObject* Stock(Il2CppObject* label, Watch& w) {
    auto face = Direct(label);
    if (unity::fonts::Loading() && !w.applied.handle) return nullptr;
    if (face && face == w.applied.get()) {
        auto original = w.stock.get();
        return metadata::IsUnityObjectAlive(original) ? original : nullptr;
    }
    if (w.applied.handle || face != w.stock.get()) {
        w.applied.reset();
        w.stock.reset();
        w.generation = 0;
        // A cloned Eris binding has no known native predecessor.
        if (!face || unity::fonts::Loading() || unity::fonts::IsCustom(face) || !w.stock.reset(face)) return nullptr;
    }
    return face;
}

bool InvokeFace(Il2CppObject* label, Il2CppObject* face) {
    if (!setFace || !Direct(label) || !metadata::IsUnityObjectAlive(face)) return false;
    void* args[] = {face};
    Il2CppObject* error = nullptr;
    api::il2cpp_runtime_invoke(setFace, label, args, &error);
    return !error && Direct(label) == face;
}

bool RestoreFace(Il2CppObject* label, Watch& w) {
    if (!w.applied.handle || !SameWatch(label, w)) return true;
    LabelScope guard(label);
    auto original = Stock(label, w);
    if (!w.applied.handle) return true;
    w.generation = 0;
    if (!original || !InvokeFace(label, original) || !guard.Current() || !SameWatch(label, w)) {
        log::Warn("[Font] restore failed or superseded");
        return false;
    }
    w.applied.reset();
    return true;
}

bool BindFace(Il2CppObject* label, Watch& w, Il2CppObject* face, unsigned generation) {
    if (!SameWatch(label, w) || generation != unity::fonts::Generation()) return false;
    auto original = Stock(label, w);
    if (!original || !face) return false;
    if (face == original) return RestoreFace(label, w);
    if (!Supported(label) || !unity::fonts::IsCustom(face)) return false;
    if (Direct(label) == face) return true;
    LabelScope guard(label);
    SavedRef previous;
    if (!previous.reset(w.applied.get()) || !w.applied.reset(face)) return false;
    bool ok = InvokeFace(label, face);
    if (!guard.Current() || !SameWatch(label, w)) return false;
    if (ok && generation == unity::fonts::Generation()) return true;
    if (previous.handle && Direct(label) == previous.get()) std::swap(previous.handle, w.applied.handle);
    RestoreFace(label, w);
    log::Warn("[Font] setter exception, changed generation or unexpected binding");
    return false;
}

std::string LabelText(Il2CppObject* label) {
    auto field = metadata::Layout().uiLabel_text;
    auto text = field ? *field.Ptr<Il2CppString*>(label) : nullptr;
    return text ? api::StringToUtf8(text) : std::string{};
}

void Reconcile(Il2CppObject* label, const std::shared_ptr<Watch>& w) {
    if (!w || !w->ready || !unity::fonts::Generation() || LabelScope::Guarded(label) ||
        !SameWatch(label, *w) || committedRows.count(label)) return;
    LabelScope guard(label);
    if (!ActiveLabel(label) || !guard.Current() || !SameWatch(label, *w)) return;
    const auto hierarchy = ComputeHierarchyPath(label);
    if (!guard.Current() || !SameWatch(label, *w)) return;
    auto path = hierarchy;
    if (path.empty() || IsDetailRow(label, path)) {
        RestoreFace(label, *w);
        return;
    }
    auto value = LabelText(label);
    bool translated = false;
    {
        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
        if (label == g_storyNameLabel) path = "story_name";
        else if (label == g_storyTextLabel) path = "story_dialogue";
        translated = g_storyLabels.count(label) != 0;
    }
    if (!translated) {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(label);
        translated = it != g_trackedLabels.end() && it->second.cachedPtr == w->identity &&
                     !value.empty() && it->second.lastAppliedText == value;
    }
    auto original = Stock(label, *w);
    if (!original || !Supported(label) || value.empty()) {
        RestoreFace(label, *w);
        return;
    }
    if (w->generation == unity::fonts::Generation() && path == w->path &&
        value == w->text && translated == w->translated) return;
    data::TextSetting rule;
    if (config::Snapshot().enable_text_settings)
        data::TranslationStore::Instance().GetTextSetting(path, rule);
    auto faces = unity::fonts::Select(rule.font, translated);
    auto chosen = original;
    for (auto face : {faces.named, faces.base}) {
        if (face && unity::fonts::CoversLabel(face, value)) {
            chosen = static_cast<Il2CppObject*>(face);
            break;
        }
    }
    if (!guard.Current() || !SameWatch(label, *w) || LabelText(label) != value ||
        Stock(label, *w) != original || !BindFace(label, *w, chosen, faces.generation)) return;
    if (!guard.Current() || !SameWatch(label, *w)) return;
    if (LabelText(label) != value || ComputeHierarchyPath(label) != hierarchy) {
        RestoreFace(label, *w);
        return;
    }
    w->text = std::move(value);
    w->path = std::move(path);
    w->translated = translated;
    w->generation = faces.generation;
}

// Reconcile only after the outermost setter. The first observation waits for
// LateUpdate so SetPreinFont can finish caching the game's original binding.
struct SetterScope {
    static inline thread_local SetterScope* top = nullptr;
    SetterScope* prior = top;
    Il2CppObject* label;
    std::shared_ptr<Watch> watch;
    explicit SetterScope(Il2CppObject* obj) : label(obj), watch(Observe(obj)) { top = this; }
    ~SetterScope() {
        top = prior;
        for (auto p = prior; p; p = p->prior) if (p->label == label) return;
        Reconcile(label, watch);
    }
};

struct PanelCursor {
    SavedRef owner;
    void* identity = nullptr;
    unsigned generation = 0;
    int next = 0, count = -1;
    void* array = nullptr;
};
thread_local std::unordered_map<Il2CppObject*, PanelCursor> panels;

void ScanPanel(Il2CppObject* panel, int& budget) {
    if (!panelWidgets || !widgetType || !labelType || !api::il2cpp_class_get_parent ||
        !api::il2cpp_gchandle_new_weakref || !metadata::IsUnityObjectAlive(panel)) return;
    if (panels.size() >= 512 && !panels.count(panel)) {
        for (auto it = panels.begin(); it != panels.end();) {
            if (!metadata::IsUnityObjectAlive(it->second.owner.get())) it = panels.erase(it);
            else ++it;
        }
        if (panels.size() >= 512) return;
    }
    auto& cursor = panels[panel];
    auto identity = metadata::GetUnityCachedPtr(panel);
    if (cursor.owner.get() != panel || cursor.identity != identity) {
        if (!cursor.owner.reset(panel, true)) return;
        cursor.identity = identity;
        cursor.generation = 0;
    }
    auto list = *panelWidgets.Ptr<void*>(panel);
    void* array = nullptr;
    int32_t count = 0;
    if (!metadata::ReadListHeader(list, widgetType, &array, &count)) {
        static std::once_flag warned;
        if (list) std::call_once(warned, [] { log::Warn("[Font] panel widget list unverified"); });
        return;
    }
    if (cursor.generation != unity::fonts::Generation() || cursor.array != array || cursor.count != count) {
        cursor.generation = unity::fonts::Generation();
        cursor.next = 0;
        cursor.array = array;
        cursor.count = count;
    }
    auto items = static_cast<Il2CppObject**>(metadata::ArrayData(array));
    while (budget > 0 && cursor.next < count) {
        --budget;
        auto obj = items[cursor.next++];
        for (auto c = obj ? obj->klass : nullptr; c; c = api::il2cpp_class_get_parent(c)) {
            if (c == labelType) { Observe(obj); break; }
        }
    }
}

void TickFonts(Il2CppObject* panel) {
    if (!setFace || !frameCount || unity::fonts::Loading()) return;
    static thread_local int lastFrame = -1, budget = 0;
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(frameCount, nullptr, nullptr, &error);
    auto frame = !error && box ? static_cast<int*>(api::il2cpp_object_unbox(box)) : nullptr;
    if (!frame) return;
    const bool first = *frame != lastFrame;
    if (first) {
        lastFrame = *frame;
        budget = 256;
        unity::fonts::EnsureLoaded();
    }
    if (!unity::fonts::Generation()) return;
    ScanPanel(panel, budget);
    if (!first) return;
    auto remaining = std::min<size_t>(64, rotation.size());
    while (remaining-- && !rotation.empty()) {
        auto label = rotation.front();
        rotation.splice(rotation.end(), rotation, rotation.begin());
        auto w = watches.at(label);
        if (!SameWatch(label, *w)) {
            Forget(label);
            committedRows.erase(label);
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            g_trackedLabels.erase(label);
            continue;
        }
        w->ready = true;
        Reconcile(label, w);
    }
}

void Hook_UIPanel_LateUpdate(Il2CppObject* self, const void* method) {
    metadata::TickVersion();
    TickFonts(self);
    texture::Tick();
    monster::PanelTick();
    skill::PanelTick();
    graphics::MaintainMenuFps();
    if (o_UIPanel_LateUpdate) o_UIPanel_LateUpdate(self, method);
}

void Hook_UILabel_OnDisable(Il2CppObject* self, const void* method) {
    LabelScope guard(self);
    ReleaseDetailRow(self);
    if (auto it = watches.find(self); it != watches.end()) {
        auto w = it->second;
        if (guard.Current() && !w->applied.handle && SameWatch(self, *w)) Forget(self);
    }
    if (o_UILabel_OnDisable) o_UILabel_OnDisable(self, method);
}

struct LayoutTrace {
    std::string path;
    const char* source = "stock";
    int id = 0;
    int entry = -1, before = -1, after = -1, original = -1;
    bool bound = false;

    void emit(Il2CppObject* label) const {
        int screen;
        if (path.find("ViewUnitTop/") != path.npos && path.find("FilterTab/") != path.npos) screen = 0;
        else if (path.find("ViewShop/") != path.npos && path.find("Tab") != path.npos) screen = 1;
        else if (path.find("PartsStoryPlate") != path.npos || path.find("storyTitleLabel") != path.npos ||
                 path.find("storyDetailLabel") != path.npos || path.find("EventStory") != path.npos) screen = 2;
        else return;
        const auto& l = metadata::Layout();
        auto read = [&](FieldOffset f) { return f ? *f.Ptr<int32_t>(label) : -1; };
        static const auto finalSize = metadata::TypedField(
            api::GetClass("Assembly-CSharp.dll", "", "UILabel"), "mFinalFontSize", "System.Int32");
        const int processed = read(finalSize);
        const int size = read(l.uiLabel_fontSize), width = read(l.uiWidget_width);
        const int overflow = read(l.uiLabel_overflow), spacing = read(l.uiLabel_spacingX);
        auto face = l.uiLabel_trueTypeFont ? *l.uiLabel_trueTypeFont.Ptr<Il2CppObject*>(label) : nullptr;
        if (!metadata::IsUnityObjectAlive(face) && l.uiLabel_bitmapFont)
            face = *l.uiLabel_bitmapFont.Ptr<Il2CppObject*>(label);
        {
            static std::mutex mutex;
            static std::array<std::unordered_set<size_t>, 3> seen;
            std::lock_guard<std::mutex> lock(mutex);
            auto& bucket = seen[screen];
            if (bucket.size() >= 64) return;
            size_t hash = std::hash<std::string>{}(path + source);
            for (int n : {original, entry, before, after, size, processed, width, overflow, spacing, id})
                hash = hash * 31 + static_cast<unsigned>(n);
            if (!bucket.insert(hash ^ std::hash<void*>{}(face)).second) return;
        }
        std::string key, name;
        data::TextSetting setting;
        if (config::Snapshot().enable_text_settings)
            data::TranslationStore::Instance().GetTextSetting(path, setting, &key);
        if (p_Object_get_name && metadata::IsUnityObjectAlive(face))
            name = api::StringToUtf8(p_Object_get_name(face, nullptr));
        log::Debug("[Layout] path=%s key=%s source=%s id=%d original=%d requested=%d entry=%d "
                   "pre=%d post=%d final=%d mFinalFontSize=%d font=%s custom=%d overflow=%d spacingX=%d width=%d",
                   path.c_str(), key.empty() ? "-" : key.c_str(), source, id, original,
                   setting.hasFontSize ? setting.fontSize : -1, entry, before, after, size, processed,
                   name.empty() ? "-" : name.c_str(), int(bound), overflow, spacing, width);
    }
};

void Hook_UILabel_ProcessText2(Il2CppObject* self, bool legacyMode, bool full, const void* method) {
    if (LabelScope::Guarded(self) || committedRows.count(self)) {
        if (o_UILabel_ProcessText2) o_UILabel_ProcessText2(self, legacyMode, full, method);
        return;
    }
    Observe(self);
    LayoutChange changes(self);
    const auto& L = metadata::Layout();
    auto cached = changes.identity;
    auto read = [&](FieldOffset f) { return cached && f ? *f.Ptr<int32_t>(self) : -1; };
    auto font = [&] { return cached && L.uiLabel_trueTypeFont ? *L.uiLabel_trueTypeFont.Ptr<void*>(self) : nullptr; };
    const bool trace = log::GetLevel() == log::Level::Debug;
    LayoutTrace record;
    if (trace) record.entry = read(L.uiLabel_fontSize);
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
    if (cached != metadata::GetUnityCachedPtr(self)) return;
    record.before = read(L.uiLabel_fontSize);
    auto beforeFont = font();
    auto overflow = read(L.uiLabel_overflow), spacing = read(L.uiLabel_spacingX);
    o_UILabel_ProcessText2(self, legacyMode, full, method);
    if (!cached || cached != metadata::GetUnityCachedPtr(self) || !L.uiLabel_text) return;
    record.after = read(L.uiLabel_fontSize);
    const bool drift = record.before != record.after || beforeFont != font() ||
                       overflow != read(L.uiLabel_overflow) || spacing != read(L.uiLabel_spacingX);
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it == g_trackedLabels.end() || it->second.cachedPtr != cached) return;
        auto& info = it->second;
        if (info.hasAppliedSettings && drift) {
            auto current = *L.uiLabel_text.Ptr<Il2CppString*>(self);
            if (current && info.lastAppliedText == api::StringToUtf8(current))
                ApplyTextSettingsToLabel(self, info, true);
        }
        if (!trace || info.detail) return;
        record.path = info.hierarchyPath;
        record.source = info.provenance;
        record.id = info.constTextId;
        if (info.origLayout.valid) record.original = info.origLayout.fontSize;
        record.bound = unity::fonts::IsCustom(font());
    }
    if (cached == metadata::GetUnityCachedPtr(self)) record.emit(self);
}

void Hook_UILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    SetterScope setter(self);
    if (!metadata::IsUnityObjectAlive(self) || IsStoryLabel(self)) {
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
    LayoutChange changes(self);
    Il2CppString* curText = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(self) : nullptr;
    if (!value || value->length <= 0) ReleaseDetailRow(self);
    else {
        if (Il2CppString* newText = EvaluateLabelText(self, value, true)) {
            value = newText;
        }
    }
    if (curText && value && api::StringsEqual(curText, value)) return;
    if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
}

void Hook_CustomUILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    SetterScope setter(self);
    if (!metadata::IsUnityObjectAlive(self) || IsStoryLabel(self)) {
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
    LayoutChange changes(self);
    Il2CppString* curText = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(self) : nullptr;
    if (!value || value->length <= 0) ReleaseDetailRow(self);
    else {
        if (Il2CppString* newText = EvaluateLabelText(self, value, true)) {
            value = newText;
        }
    }
    if (curText && value && api::StringsEqual(curText, value)) return;
    if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
}

void Hook_CustomUILabel_SetText(Il2CppObject* self, Il2CppString* str, void* args, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(self, str, args, method);
        return;
    }
    SetterScope setter(self);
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
            if (IsDetailRow(self, path)) {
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

        LayoutChange changes(self);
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
                 (cfg.ui_regex && modules::Builtins().Regex().Translate(orig, translated, LookupCapture)) ||
                 (story::AllowUiFallback() && store.TranslateStoryFallback(orig, translated))) &&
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
    if (t_suppressConstTextDepth > 0) {
        t_lastConstText = {origResult, "", textId, false, false};
        return origResult;
    }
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
    if (t_suppressConstTextDepth > 0) {
        auto result = o_ConstText_Format ? o_ConstText_Format(textId, args, method) : nullptr;
        t_lastConstText = {result, "", 0, false, true};
        return result;
    }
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

ScopedConstTextSuppression::ScopedConstTextSuppression() { ++t_suppressConstTextDepth; }
ScopedConstTextSuppression::~ScopedConstTextSuppression() { --t_suppressConstTextDepth; }

std::string HierarchyPath(void* label) {
    return ComputeHierarchyPath(static_cast<Il2CppObject*>(label));
}

bool CanPositionRows() {
    return p_Component_get_transform && p_Transform_get_parent && p_Transform_get_localPosition &&
           p_Transform_set_localPosition && labelMarkChanged && activeEnabled &&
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

bool TranslateSkill(const std::string& key, std::string& translated) {
    return data::TranslationStore::Instance().TranslateUIPath("*", key, translated) ||
           modules::Builtins().Regex().Translate(key, translated, LookupCapture);
}

LabelScope::LabelScope(void* object, bool rebind)
    : previous(currentScope), label(object), identity(metadata::GetUnityCachedPtr(object)) {
    currentScope = this;
    if (label && rebind) {
        for (auto p = previous; p; p = p->previous)
            if (p->label == label) p->current = false;
        ReleaseDetailRow(label);
    }
}
LabelScope::~LabelScope() { currentScope = previous; }
bool LabelScope::Current() const {
    return current && identity && metadata::GetUnityCachedPtr(label) == identity;
}
bool LabelScope::Guarded(void* object) {
    for (auto p = currentScope; p; p = p->previous)
        if (p->label == object && p->identity == metadata::GetUnityCachedPtr(object)) return true;
    return false;
}

void* OriginalFace(void* object) {
    auto label = static_cast<Il2CppObject*>(object);
    if (!Supported(label) || unity::fonts::Loading()) return nullptr;
    auto watch = Observe(label);
    return watch ? Stock(label, *watch) : nullptr;
}

void ReleaseDetailRow(void* object) {
    auto label = static_cast<Il2CppObject*>(object);
    if (!label) return;
    LabelScope guard(label);
    auto node = committedRows.extract(label);
    if (node.empty()) {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        node = g_trackedLabels.extract(label);
    }
    if (!node.empty()) RestoreLayout(label, node.mapped());
    if (!guard.Current()) return;
    auto it = watches.find(label);
    auto watch = it != watches.end() ? it->second : nullptr;
    if (watch) RestoreFace(label, *watch);
}

RowResult CommitDetailRow(void* object, const LabelScope& scope, const std::string& expected,
                          const DetailRow& style, const std::function<bool()>& owns) {
    auto label = static_cast<Il2CppObject*>(object);
    const auto& l = metadata::Layout();
    auto valid = [&] {
        return scope.Current() && owns() && ActiveLabel(label) && scope.Current() && owns() &&
               !unity::fonts::Loading() && style.generation == unity::fonts::Generation() &&
               Supported(label) && !expected.empty() && LabelText(label) == expected &&
               detail_ui::Read<int>(label, detail_ui::fontStyle) == style.fontStyle;
    };
    auto fail = [&]() -> RowResult {
        if (scope.Current()) ReleaseDetailRow(label);
        return {0, 0, !scope.Current()};
    };
    if (!valid() || !style.stock || !style.face || OriginalFace(label) != style.stock) return fail();
    auto watch = Observe(label);
    TrackedLabelInfo info;
    info.cachedPtr = metadata::GetUnityCachedPtr(label);
    info.detail = style;
    info.lastAppliedText = expected;
    auto& baseline = info.origLayout;
    CaptureLayout(label, baseline);
    const auto& rule = style.setting;
    float x = baseline.useFloatSpacing ? baseline.fractionalX : baseline.spacingX;
    float y = baseline.useFloatSpacing ? baseline.fractionalY : baseline.spacingY;
    auto trans = p_Component_get_transform(label, nullptr);
    if (!metadata::IsUnityObjectAlive(trans)) return fail();
    info.child = metadata::GetUnityCachedPtr(trans);
    info.parent = metadata::GetUnityCachedPtr(p_Transform_get_parent(trans, nullptr));
    info.origLocalPos = p_Transform_get_localPosition(trans, nullptr);
    info.hasOrigLocalPos = true;
    if (!info.parent || !std::isfinite(info.origLocalPos.y) || !valid()) return fail();
    if (!watch || baseline.rawSize != style.nativeSize ||
        (!rule.hasSpacingX && x != style.nativeX) || (!rule.hasSpacingY && y != style.nativeY) ||
        !BindFace(label, *watch, static_cast<Il2CppObject*>(style.face), style.generation) ||
        !valid() || Direct(label) != style.face || !SameWatch(label, *watch)) return fail();

    ApplyTextSettingsToLabel(label, info, true);
    if (!scope.Current()) return fail();
    const float ownedY = info.ownedY;
    const auto parent = info.parent;
    const auto child = info.child;
    bool positioned = info.hasAppliedOffset;
    committedRows.emplace(label, std::move(info));
    if (!positioned) return fail();
    if (!valid() || !MarkChanged(label) || !valid() || !committedRows.count(label)) return fail();
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(detail_ui::getPrintedSize, label, nullptr, &error);
    auto size = !error && box ? static_cast<const detail_ui::Vec2*>(api::il2cpp_object_unbox(box)) : nullptr;
    if (!size || !std::isfinite(size->x) || !std::isfinite(size->y)) return fail();
    float width = size->x;
    if (!valid() || !SameWatch(label, *watch) || !committedRows.count(label) ||
        Direct(label) != style.face || detail_ui::Read<bool>(label, l.uiLabel_shouldBeProcessed, true) ||
        detail_ui::Read<int>(label, l.uiLabel_fontSize) != rule.fontSize ||
        detail_ui::Read<int>(label, l.uiWidget_width) != rule.width ||
        detail_ui::Read<int>(label, l.uiLabel_overflow) != rule.overflow) return fail();
    trans = p_Component_get_transform(label, nullptr);
    if (metadata::GetUnityCachedPtr(trans) != child ||
        metadata::GetUnityCachedPtr(p_Transform_get_parent(trans, nullptr)) != parent ||
        !(std::abs(p_Transform_get_localPosition(trans, nullptr).y - ownedY) < 0.001f)) return fail();
    LabelLayoutSnapshot actual;
    CaptureLayout(label, actual);
    if ((actual.useFloatSpacing ? actual.fractionalX : actual.spacingX) != style.nativeX ||
        (actual.useFloatSpacing ? actual.fractionalY : actual.spacingY) != style.nativeY ||
        actual.height != rule.height || actual.maxLineCount != 1 || actual.alignment != rule.alignment ||
        actual.overflowEllipsis) return fail();
    int finalSize = detail_ui::Read<int>(label, detail_ui::finalFontSize);
    if (finalSize <= 0) return fail();
    return {finalSize, width, false};
}

void SetStoryLabels(void* textLabel, void* nameLabel) {
    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
    g_storyTextLabel = textLabel;
    g_storyNameLabel = nameLabel;
    if (textLabel) g_storyLabels.insert(textLabel);
    if (nameLabel) g_storyLabels.insert(nameLabel);
}

void ClearStoryLabels() {
    decltype(g_storyLabelStates) states;
    {
        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
        g_storyTextLabel = nullptr;
        g_storyNameLabel = nullptr;
        g_storyLabels.clear();
        states.swap(g_storyLabelStates);
    }
    for (auto& item : states) {
        auto& state = item.second;
        if (!state.owner.handle) continue;
        auto label = api::il2cpp_gchandle_get_target(state.owner.handle);
        if (!label || state.info.cachedPtr != metadata::GetUnityCachedPtr(label)) continue;
        LayoutChange changes(label);
        RestoreLayout(label, state.info);
        if (auto it = watches.find(label); it != watches.end()) {
            auto w = it->second;
            RestoreFace(label, *w);
            w->generation = 0;
        }
    }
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
    auto read=[](const char* file,std::streamoff limit=8*1024*1024) {
        std::ifstream in(config::GetTranslationsDirectory()+"/"+file,std::ios::binary|std::ios::ate);
        if (!in || in.tellg()>limit) return std::string{};
        in.seekg(0);
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    auto& r=modules::Builtins();
    auto cfg=config::Snapshot();
    r.Regex().enabled=cfg.ui_regex && cfg.ui_regex_valid;
    r.Aliases().enabled=cfg.unit_search_alias && cfg.unit_search_alias_valid;
    r.Regex().Load(read("ui_regex.json",modules::UiRegex::MaxFile));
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
    labelType = label;
    widgetType = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    panelWidgets = metadata::TypedField(api::GetClass("Assembly-CSharp.dll", "", "UIPanel"),
                                       "widgets", "System.Collections.Generic.List<UIWidget>");
    if (!panelWidgets) log::Warn("[Font] UIPanel.widgets unavailable, pre-hook coverage unverified");
    frameCount = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Time"),
                              "get_frameCount", true, "System.Int32", {});
    activeEnabled = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Behaviour"),
                                 "get_isActiveAndEnabled", false, "System.Boolean", {});
    auto setter = api::ResolveDeclaredInstance(label, "set_trueTypeFont", "System.Void", {"UnityEngine.Font"});
    if (setter && api::GetMethodPointer(setter) && frameCount && activeEnabled && api::il2cpp_runtime_invoke &&
        api::il2cpp_object_unbox && api::il2cpp_gchandle_get_target && api::il2cpp_gchandle_free &&
        setter == api::Resolve(label, "set_trueTypeFont", false, "System.Void", {"UnityEngine.Font"}))
        setFace = setter;
    else log::Warn("[Font] setter or UI lifecycle metadata unavailable, retaining native faces");
    labelMarkChanged = api::Resolve(label, "MarkAsChanged", false, "System.Void", {});
    rowSetPosition = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Transform"),
                                  "set_localPosition", false, "System.Void", {"UnityEngine.Vector3"});
    if (!labelMarkChanged) log::Warn("[Layout] missing_method=UILabel.MarkAsChanged");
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
