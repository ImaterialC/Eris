#include "hooks/ui_hook.h"
#include "hooks/detail_metrics.h"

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
#include "platform/services.h"
#include "unity/font_manager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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
using OnFillFn = void (*)(Il2CppObject* self, void* verts, void* uvs, void* cols, const void* method);
using UpdateGeometryFn = bool (*)(Il2CppObject* self, int32_t frame, const void* method);
using OnFontChangedFn = void (*)(Il2CppObject* font, const void* method);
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
using CorrectIllegalCharsFn = Il2CppString* (*)(Il2CppObject* label, Il2CppString* str, const void* method);
using SetTitleTextFn = void (*)(Il2CppObject* self, Il2CppString* title, const void* method);
using GetChildCountFn = int32_t (*)(Il2CppObject* trans, const void* method);
using GetChildFn = Il2CppObject* (*)(Il2CppObject* trans, int32_t index, const void* method);

// Strict AAPCS64 / SysV x86_64 by-value HFA Vector3 calling convention (NO hidden return ptr).
using GetLocalPositionFn = Vector3 (*)(void* transform, const void* method);
using SetLocalPositionFn = void (*)(void* transform, Vector3 value, const void* method);

SetTextFn o_UILabel_set_text = nullptr;
SetTextFn o_CustomUILabel_set_text = nullptr;
SetTextFn o_UIText_set_text = nullptr;
CustomSetTextArgsFn o_CustomUILabel_SetText = nullptr;
ProcessText2Fn o_UILabel_ProcessText2 = nullptr;
OnFillFn o_UILabel_OnFill = nullptr;
UpdateGeometryFn o_UIWidget_UpdateGeometry = nullptr;
OnFontChangedFn o_UILabel_OnFontChanged = nullptr;
OnDisableFn o_UILabel_OnDisable = nullptr;
LateUpdateFn o_UIPanel_LateUpdate = nullptr;
ConstTextNameFn o_ConstText_Name = nullptr;
ConstTextFormatFn o_ConstText_Format = nullptr;
SetInfoFn o_PartsEquip_setInfo = nullptr;
SetAlertFn o_PartsEquip_setAlert = nullptr;
SetActiveFn o_SetActive_Go = nullptr;
SetActiveFn o_SetActive_Mono = nullptr;
CorrectIllegalCharsFn o_TextUtil_CorrectIllegalCharacters = nullptr;
SetTitleTextFn o_PartsHeader_SetTitleText = nullptr;

GetTransformFn p_Component_get_transform = nullptr;
GetParentFn p_Transform_get_parent = nullptr;
GetNameFn p_Object_get_name = nullptr;
GetLocalPositionFn p_Transform_get_localPosition = nullptr;
SetLocalPositionFn p_Transform_set_localPosition = nullptr;
GetChildCountFn p_Transform_get_childCount = nullptr;
GetChildFn p_Transform_GetChild = nullptr;
const MethodInfo* rowSetPosition = nullptr;
const MethodInfo* labelMarkChanged = nullptr;
const MethodInfo* widgetMarkChanged = nullptr;
const MethodInfo* setFace = nullptr;
const MethodInfo* activeEnabled = nullptr;
const MethodInfo* goGetComponentByType = nullptr;
const MethodInfo* rectUpdateAnchors = nullptr;
const MethodInfo* labelGetPrintedSize = nullptr;
GetGameObjectFn p_Component_get_gameObject = nullptr;
GetActiveSelfFn p_GameObject_get_activeSelf = nullptr;

FieldOffset useFloat, floatX, floatY, widgetChanged, correctIllegalCharacters;
FieldOffset widgetPivot, rectLeftAnchor, rectRightAnchor, anchorTarget, anchorAbsolute;
FieldOffset labelCalculatedSize, panelClipping, panelClipRange, panelClipSoftness;
FieldOffset hdrTitleLabel, hdrTitleLabel2nd, hdrUnderLine, hdrLeftOffset, hdrRightOffset;

Il2CppClass* g_uiWidgetClass = nullptr;
Il2CppClass* g_uiSpriteClass = nullptr;
Il2CppClass* g_uiLabelClass = nullptr;
Il2CppClass* g_uiPanelClass = nullptr;

// Immortal System.Type GC handles (initialized once at Install(), never freed during atexit).
uintptr_t g_typeUIWidget = 0;
uintptr_t g_typeUISprite = 0;
uintptr_t g_typeUIPanel = 0;
uintptr_t g_typeTweenPosition = 0;
uintptr_t g_typeAnimation = 0;
uintptr_t g_typeAnimator = 0;

struct HeaderSnapshot {
    int32_t origTitleWidth = 0;
    int32_t origTitle2Overflow = 1;
    int32_t origTitle2RightAbs = 360;
    int32_t origUnderLineWidth = 346;
    bool modified = false;
};
std::mutex g_headerMutex;
std::unordered_map<void*, HeaderSnapshot> g_headerSnapshots;

// A snapshot can outlive the original managed field assignment. Keep its
// references rooted, and still check native Unity lifetime before restoring.
struct SavedRef {
    uintptr_t handle = 0;
    SavedRef() = default;
    SavedRef(const SavedRef&) = delete;
    SavedRef& operator=(const SavedRef&) = delete;
    SavedRef(SavedRef&& other) noexcept : handle(std::exchange(other.handle, 0)) {}
    SavedRef& operator=(SavedRef&& other) noexcept {
        if (this != &other) {
            if (handle) api::il2cpp_gchandle_free(handle);
            handle = std::exchange(other.handle, 0);
        }
        return *this;
    }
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
    bool containerMeasured = false;
    int32_t containerWidth = 0;
    float containerOffsetX = 0.0f;
    bool overflowGuarded = false;
};

struct TrackedLabelInfo {
    void* cachedPtr = nullptr;
    std::string hierarchyPath;
    std::string lastAppliedText;
    const char* provenance = "stock";
    int32_t constTextId = 0;
    bool hasCustomTextId = false;
    bool isTranslated = false;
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
    SavedRef stockFont;
    SavedRef appliedFont;
    unsigned appliedFontGen = 0;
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

thread_local LabelScope* currentScope = nullptr;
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

// OnFill / UIPanel.LateUpdate deferral & dynamic font atlas UV rebuild guard.
thread_local int t_inOnFillDepth = 0;
thread_local int t_inPanelLateUpdateDepth = 0;
thread_local uint64_t t_onFontChangedGen = 0;
thread_local unsigned t_lastSweptGen = 0;

struct PendingFlush {
    Il2CppObject* label = nullptr;
    void* identity = nullptr;
    bool rebindFont = false;
    bool dirty = false;
};
thread_local std::vector<PendingFlush> t_pendingFlush;
thread_local std::unordered_map<Il2CppObject*, size_t> t_pendingFlushIndex;

bool ShouldDeferPanelMutation() {
    return t_inOnFillDepth > 0 || t_inPanelLateUpdateDepth > 0;
}

void QueuePendingFlush(Il2CppObject* label, void* identity, bool rebindFont, bool dirty) {
    if (!label || !identity) return;
    if (auto it = t_pendingFlushIndex.find(label); it != t_pendingFlushIndex.end()) {
        auto& entry = t_pendingFlush[it->second];
        entry.identity = identity;
        entry.rebindFont |= rebindFont;
        entry.dirty |= dirty;
        return;
    }
    if (t_pendingFlush.size() >= kMaxTrackedLabels) return;
    t_pendingFlushIndex.emplace(label, t_pendingFlush.size());
    t_pendingFlush.push_back({label, identity, rebindFont, dirty});
}

// Forward declarations for outer-boundary lock-free flush.
void FlushLabelOuter(Il2CppObject* label, void* identity,
                     std::vector<std::function<void()>>& offsets,
                     bool rebindFont, bool dirty);

bool IsSubclassOf(Il2CppClass* klass, Il2CppClass* base);

bool MarkWidgetChanged(Il2CppObject* widget) {
    if (!api::il2cpp_runtime_invoke || !metadata::IsUnityObjectAlive(widget) || !widget->klass) return false;
    // runtime_invoke calls the supplied implementation directly. UILabel's override
    // writes mShouldBeProcessed beyond the end of the header's UISprite.
    const bool isLabel = widget->klass == metadata::Layout().customUILabelClass ||
                         IsSubclassOf(widget->klass, g_uiLabelClass);
    if (!isLabel && !IsSubclassOf(widget->klass, g_uiWidgetClass)) return false;
    const MethodInfo* method = isLabel ? labelMarkChanged : widgetMarkChanged;
    if (!method) return false;
    Il2CppObject* error = nullptr;
    api::il2cpp_runtime_invoke(method, widget, nullptr, &error);
    if (error) {
        static std::once_flag labelWarned, widgetWarned;
        std::call_once(isLabel ? labelWarned : widgetWarned, [isLabel] {
            log::Warn("[Layout] invoke_failed=%s.MarkAsChanged", isLabel ? "UILabel" : "UIWidget");
        });
    }
    return !error;
}

// Nested setters and ProcessText may run synchronously for the same label.
// Flush offsets, font binding (set_trueTypeFont), and MarkAsChanged once at
// the outer hook boundary — after native set_text / SetPreinFont completes
// and after all tracking mutexes have been released.
struct LayoutChange {
    static inline thread_local LayoutChange* active = nullptr;
    LayoutChange* prior = active;
    Il2CppObject* label;
    void* identity;
    bool dirty = false;
    bool rebindFont = false;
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
    static void RequestFont(Il2CppObject* obj) {
        for (auto p = active; p; p = p->prior) {
            if (p->label == obj) {
                p->rebindFont = true;
                return;
            }
        }
    }
    ~LayoutChange() {
        active = prior;
        if (!identity || identity != metadata::GetUnityCachedPtr(label)) return;
        for (auto p = prior; p; p = p->prior) {
            if (p->label == label) {
                p->dirty |= dirty;
                p->rebindFont |= rebindFont;
                for (auto& work : offsets) p->offsets.push_back(std::move(work));
                return;
            }
        }
        if (!dirty && !rebindFont && offsets.empty()) return;
        if (ShouldDeferPanelMutation()) {
            for (auto& work : offsets) {
                if (identity != metadata::GetUnityCachedPtr(label)) return;
                work();
            }
            QueuePendingFlush(label, identity, rebindFont, dirty);
            return;
        }
        FlushLabelOuter(label, identity, offsets, rebindFont, dirty);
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
    if (skill::IsDetailLabel(label)) return true;
    constexpr std::string_view kDetailLeaf = "/DetailLabel";
    if (path.size() < kDetailLeaf.size() ||
        path.compare(path.size() - kDetailLeaf.size(), kDetailLeaf.size(), kDetailLeaf) != 0) {
        return false;
    }
    return path.find("PartsUnitSkillDetailTextPlate/") != path.npos ||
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

bool ActiveLabel(Il2CppObject* label) {
    if (!activeEnabled || !metadata::IsUnityObjectAlive(label)) return false;
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(activeEnabled, label, nullptr, &error);
    auto result = !error && box ? static_cast<uint8_t*>(api::il2cpp_object_unbox(box)) : nullptr;
    return result && *result == 1;
}

std::string LabelText(Il2CppObject* label) {
    auto field = metadata::Layout().uiLabel_text;
    auto text = field ? *field.Ptr<Il2CppString*>(label) : nullptr;
    return text ? api::StringToUtf8(text) : std::string{};
}

// Track the label's original native TTF without invoking any Unity methods.
Il2CppObject* ResolveStockLocked(Il2CppObject* label, TrackedLabelInfo& info) {
    auto face = Direct(label);
    if (unity::fonts::Loading() && !info.appliedFont.handle) return nullptr;
    if (face && face == info.appliedFont.get()) {
        auto original = info.stockFont.get();
        return metadata::IsUnityObjectAlive(original) ? original : nullptr;
    }
    if (info.appliedFont.handle || face != info.stockFont.get()) {
        info.appliedFont.reset();
        info.stockFont.reset();
        info.appliedFontGen = 0;
        // Never adopt a custom Eris font as the label's stock baseline.
        if (!face || unity::fonts::Loading() || unity::fonts::IsCustom(face) ||
            !info.stockFont.reset(face)) {
            return nullptr;
        }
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

void SetLabelPosition(Il2CppObject* transform, Vector3 pos, bool detailRow) {
    if (detailRow && rowSetPosition && api::il2cpp_runtime_invoke) {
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

// Pure POD layout field writer — safe to run while holding tracking mutexes.
// Never invokes IL2CPP/Unity methods when !allowDetailTransform.
bool ApplyLayoutPodFields(Il2CppObject* lbl, TrackedLabelInfo& info, const data::TextSetting& setting) {
    const auto& L = metadata::Layout();
    bool dirty = false;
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
    return dirty;
}

void ApplyTextSettingsToLabel(Il2CppObject* lbl, TrackedLabelInfo& info, bool isTranslated) {
    if (!metadata::IsUnityObjectAlive(lbl) || metadata::GetUnityCachedPtr(lbl) != info.cachedPtr) return;
    info.isTranslated = isTranslated;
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
                                     original.overflow, original.maxLineCount,
                                     original.containerWidth, original.containerOffsetX)) hasSetting = true;
    }

    bool dirty = false;
    if (hasSetting) {
        dirty = ApplyLayoutPodFields(lbl, info, setting);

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

// Pure POD layout re-assertion for FlushLabelOuter — safe while holding tracking
// mutexes because it never touches Transform or queues LayoutChange::Offset callbacks.
void ReassertPodLayoutLocked(Il2CppObject* lbl, TrackedLabelInfo& info) {
    if (!info.origLayout.valid || !info.isTranslated || info.detail) return;
    const auto cfg = config::Snapshot();
    if (!cfg.enable_text_settings) return;
    data::TextSetting setting;
    bool hasSetting = data::TranslationStore::Instance().GetTextSetting(info.hierarchyPath, setting);
    const auto& o = info.origLayout;
    if (data::FitTranslatedLabel(setting, info.hierarchyPath, o.width, o.height, o.overflow, o.maxLineCount,
                                 o.containerWidth, o.containerOffsetX)) {
        hasSetting = true;
    }
    if (hasSetting && ApplyLayoutPodFields(lbl, info, setting)) {
        const auto& L = metadata::Layout();
        if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(lbl) = true;
    }
}

// Lock-free outer-boundary font + layout flush. Never called while holding
// g_trackedMutex or g_storyLabelsMutex, and never called inside OnFill / LateUpdate.
void FlushLabelOuter(Il2CppObject* label, void* identity,
                     std::vector<std::function<void()>>& offsets,
                     bool rebindFont, bool dirty) {
    for (auto& work : offsets) {
        if (!identity || identity != metadata::GetUnityCachedPtr(label)) return;
        work();
    }
    if (!identity || identity != metadata::GetUnityCachedPtr(label)) return;

    bool invokedFace = false;
    const unsigned gen = unity::fonts::Generation();

    if (rebindFont && setFace && !unity::fonts::Loading() && gen > 0 && !LabelScope::Guarded(label)) {
        const bool isStory = IsStoryLabel(label);
        std::string path;
        std::string appliedText;
        bool translated = false;
        bool hasAppliedSettings = false;
        bool hasDetail = false;
        Il2CppObject* detailFace = nullptr;
        unsigned detailGen = 0;
        Il2CppObject* stock = nullptr;
        Il2CppObject* applied = nullptr;
        bool found = false;

        auto snapshot = [&](TrackedLabelInfo& info) {
            if (info.cachedPtr != identity) return;
            found = true;
            stock = ResolveStockLocked(label, info);
            applied = info.appliedFont.get();
            path = info.hierarchyPath;
            appliedText = info.lastAppliedText;
            translated = isStory || info.isTranslated;
            hasAppliedSettings = info.hasAppliedSettings;
            if (info.detail) {
                hasDetail = true;
                detailFace = static_cast<Il2CppObject*>(info.detail->face);
                detailGen = info.detail->generation;
            }
        };

        if (isStory) {
            std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
            if (auto it = g_storyLabelStates.find(label); it != g_storyLabelStates.end()) {
                snapshot(it->second.info);
            }
        } else {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            if (auto it = g_trackedLabels.find(label); it != g_trackedLabels.end()) {
                snapshot(it->second);
            }
        }

        if (found && identity == metadata::GetUnityCachedPtr(label)) {
            const std::string value = LabelText(label);
            Il2CppObject* desired = nullptr;

            if (!stock || !Supported(label) || value.empty()) {
                if (applied && metadata::IsUnityObjectAlive(stock) && Direct(label) != stock) {
                    desired = stock;
                }
            } else if (hasDetail) {
                if (detailGen == gen && value == appliedText &&
                    metadata::IsUnityObjectAlive(detailFace)) {
                    desired = detailFace;
                }
            } else {
                data::TextSetting rule;
                if (config::Snapshot().enable_text_settings && !path.empty()) {
                    data::TranslationStore::Instance().GetTextSetting(path, rule);
                }
                const auto faces = unity::fonts::Select(rule.font, translated);
                desired = stock;
                if (faces.generation == gen) {
                    for (auto face : {faces.named, faces.base}) {
                        if (face && unity::fonts::CoversLabel(face, value)) {
                            desired = static_cast<Il2CppObject*>(face);
                            break;
                        }
                    }
                }
            }

            if (desired && Direct(label) != desired && identity == metadata::GetUnityCachedPtr(label)) {
                // Re-assert applied POD layout fields right before set_trueTypeFont
                // so NGUI's synchronous ProcessAndRequest() commits font + layout atomically
                // even if SetPreinFont() or native set_text reset mFontSize/mOverflow.
                if (hasAppliedSettings && !hasDetail) {
                    if (isStory) {
                        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
                        if (auto it = g_storyLabelStates.find(label);
                            it != g_storyLabelStates.end() && it->second.info.cachedPtr == identity)
                            ReassertPodLayoutLocked(label, it->second.info);
                    } else {
                        std::lock_guard<std::mutex> lock(g_trackedMutex);
                        if (auto it = g_trackedLabels.find(label);
                            it != g_trackedLabels.end() && it->second.cachedPtr == identity)
                            ReassertPodLayoutLocked(label, it->second);
                    }
                }

                LabelScope guard(label);
                const bool ok = InvokeFace(label, desired);
                const bool stillCurrent = guard.Current() &&
                                          identity == metadata::GetUnityCachedPtr(label) &&
                                          gen == unity::fonts::Generation();
                if (ok && stillCurrent) {
                    invokedFace = true;
                    auto commit = [&](TrackedLabelInfo& info) {
                        if (info.cachedPtr != identity) return;
                        if (unity::fonts::IsCustom(desired)) {
                            info.appliedFont.reset(desired);
                        } else {
                            info.appliedFont.reset();
                        }
                        info.appliedFontGen = gen;
                    };
                    if (isStory) {
                        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
                        if (auto it = g_storyLabelStates.find(label); it != g_storyLabelStates.end())
                            commit(it->second.info);
                    } else {
                        std::lock_guard<std::mutex> lock(g_trackedMutex);
                        if (auto it = g_trackedLabels.find(label); it != g_trackedLabels.end())
                            commit(it->second);
                    }
                } else if (!ok && stillCurrent && metadata::IsUnityObjectAlive(stock) && Direct(label) != stock) {
                    InvokeFace(label, stock);
                    log::Warn("[Font] setter failed or superseded, restored stock face");
                }
            } else if (desired && Direct(label) == desired) {
                auto markSynced = [&](TrackedLabelInfo& info) {
                    if (info.cachedPtr != identity) return;
                    if (unity::fonts::IsCustom(desired)) {
                        if (info.appliedFont.get() != desired) info.appliedFont.reset(desired);
                    } else if (info.appliedFont.handle) {
                        info.appliedFont.reset();
                    }
                    info.appliedFontGen = gen;
                };
                if (isStory) {
                    std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
                    if (auto it = g_storyLabelStates.find(label); it != g_storyLabelStates.end())
                        markSynced(it->second.info);
                } else {
                    std::lock_guard<std::mutex> lock(g_trackedMutex);
                    if (auto it = g_trackedLabels.find(label); it != g_trackedLabels.end())
                        markSynced(it->second);
                }
            }
        }
    }

    if (dirty && !invokedFace && identity == metadata::GetUnityCachedPtr(label)) {
        LabelScope guard(label);
        MarkWidgetChanged(label);
    }
}

void FlushPendingQueue() {
    if (ShouldDeferPanelMutation() || t_pendingFlush.empty()) return;
    std::vector<PendingFlush> batch;
    batch.swap(t_pendingFlush);
    t_pendingFlushIndex.clear();
    std::vector<std::function<void()>> noOffsets;
    for (const auto& item : batch) {
        if (!item.label || item.identity != metadata::GetUnityCachedPtr(item.label)) continue;
        FlushLabelOuter(item.label, item.identity, noOffsets, item.rebindFont, item.dirty);
    }
}

void SweepOnFontGenerationChange() {
    const unsigned gen = unity::fonts::Generation();
    if (!setFace || unity::fonts::Loading() || gen == 0 || gen == t_lastSweptGen) return;
    t_lastSweptGen = gen;

    std::vector<std::pair<Il2CppObject*, void*>> targets;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        targets.reserve(g_trackedLabels.size() + 8);
        for (auto it = g_trackedLabels.begin(); it != g_trackedLabels.end();) {
            void* cur = metadata::GetUnityCachedPtr(it->first);
            if (!cur || cur != it->second.cachedPtr) {
                it = g_trackedLabels.erase(it);
                continue;
            }
            if (!it->second.detail) {
                targets.emplace_back(it->first, cur);
            }
            ++it;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_storyLabelsMutex);
        for (const auto& item : g_storyLabelStates) {
            auto lbl = static_cast<Il2CppObject*>(item.first);
            void* cur = metadata::GetUnityCachedPtr(lbl);
            if (cur && cur == item.second.info.cachedPtr) {
                targets.emplace_back(lbl, cur);
            }
        }
    }

    std::vector<std::function<void()>> noOffsets;
    for (const auto& [lbl, identity] : targets) {
        if (identity != metadata::GetUnityCachedPtr(lbl)) continue;
        FlushLabelOuter(lbl, identity, noOffsets, /*rebindFont=*/true, /*dirty=*/false);
    }
}

void ApplyStoryLabelSettings(Il2CppObject* lbl, const char* settingTag) {
    const auto& l = metadata::Layout();
    auto value = l.uiLabel_text ? *l.uiLabel_text.Ptr<Il2CppString*>(lbl) : nullptr;
    auto ptr = metadata::GetUnityCachedPtr(lbl);
    if (!ptr || !api::il2cpp_gchandle_new || !api::il2cpp_gchandle_free || !api::il2cpp_gchandle_get_target) return;
    {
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
    LayoutChange::RequestFont(lbl);
}

static bool LookupCapture(const std::string& value, std::string& translated) {
    auto& store = data::TranslationStore::Instance();
    return store.TranslateUIPath("*", value, translated) ||
           store.TranslateStoryFallback(value, translated);
}

bool IsSubclassOf(Il2CppClass* klass, Il2CppClass* base) {
    if (!klass || !base) return false;
    if (klass == base) return true;
    if (!api::il2cpp_class_get_parent) return false;
    for (auto* c = api::il2cpp_class_get_parent(klass); c; c = api::il2cpp_class_get_parent(c)) {
        if (c == base) return true;
    }
    return false;
}

uintptr_t CacheSystemType(Il2CppClass* klass) {
    if (!klass || !api::il2cpp_class_get_type || !api::il2cpp_type_get_object || !api::il2cpp_gchandle_new) {
        return 0;
    }
    const void* type = api::il2cpp_class_get_type(klass);
    if (!type) return 0;
    Il2CppObject* typeObj = api::il2cpp_type_get_object(type);
    if (!typeObj) return 0;
    return api::il2cpp_gchandle_new(typeObj, false);
}

Il2CppObject* GetComponentByType(Il2CppObject* go, uintptr_t typeHandle) {
    if (!go || !typeHandle || !goGetComponentByType || !api::il2cpp_runtime_invoke ||
        !api::il2cpp_gchandle_get_target || !metadata::IsUnityObjectAlive(go)) {
        return nullptr;
    }
    Il2CppObject* typeObj = api::il2cpp_gchandle_get_target(typeHandle);
    if (!typeObj) return nullptr;
    void* args[] = {typeObj};
    Il2CppObject* error = nullptr;
    Il2CppObject* comp = api::il2cpp_runtime_invoke(goGetComponentByType, go, args, &error);
    if (error || !metadata::IsUnityObjectAlive(comp)) return nullptr;
    return comp;
}

bool HasHorizontalAnchor(Il2CppObject* widget) {
    if (!widget || !anchorTarget) return false;
    auto checkAnchor = [&](FieldOffset anchorField) -> bool {
        if (!anchorField) return false;
        Il2CppObject* ap = *anchorField.Ptr<Il2CppObject*>(widget);
        if (!ap) return false;
        Il2CppObject* target = *anchorTarget.Ptr<Il2CppObject*>(ap);
        return metadata::IsUnityObjectAlive(target);
    };
    return checkAnchor(rectLeftAnchor) || checkAnchor(rectRightAnchor);
}

bool ReadWidgetBox(Il2CppObject* widget, float x, float y, data::WidgetBox& out) {
    const auto& L = metadata::Layout();
    if (!widget || !L.uiWidget_width || !L.uiWidget_height || !metadata::IsUnityObjectAlive(widget)) return false;
    const int32_t w = *L.uiWidget_width.Ptr<int32_t>(widget);
    const int32_t h = *L.uiWidget_height.Ptr<int32_t>(widget);
    if (w <= 0 || h <= 0) return false;
    out.x = x;
    out.y = y;
    out.width = w;
    out.height = h;
    out.pivot = widgetPivot ? *widgetPivot.Ptr<int32_t>(widget) : 4;
    out.isDynamicLabel = false;
    if (g_uiLabelClass && IsSubclassOf(widget->klass, g_uiLabelClass)) {
        const int32_t ov = L.uiLabel_overflow ? *L.uiLabel_overflow.Ptr<int32_t>(widget) : 0;
        out.isDynamicLabel = (ov == 2 || w <= 16);
    }
    return true;
}

// Measures enclosing button/pill/badge UISprite inner span minus ALL active sibling
// UIWidgets (+ 1-level child UIWidgets of sibling sub-containers). Must be called
// OUTSIDE tracking mutexes.
void MeasureContainerSpan(Il2CppObject* label, std::string_view path,
                          int32_t& outWidth, float& outOffsetX) {
    outWidth = 0;
    outOffsetX = 0.0f;
    const auto& L = metadata::Layout();
    if (!label || !metadata::IsUnityObjectAlive(label) || !g_typeUIWidget || !g_typeUISprite ||
        !p_Component_get_transform || !p_Transform_get_parent || !p_Transform_get_localPosition ||
        !p_Transform_get_childCount || !p_Transform_GetChild || !p_Component_get_gameObject ||
        !p_GameObject_get_activeSelf || !L.uiWidget_width || !L.uiWidget_height ||
        !L.uiLabel_overflow || !L.uiLabel_maxLineCount) {
        return;
    }
    if (path == "story_dialogue" || path == "story_name" ||
        path.find("PartsMonsterDetailTextPlate/") != path.npos ||
        path.find("PartsUnitSkillDetailTextPlate/") != path.npos) {
        return;
    }

    const int32_t ov = *L.uiLabel_overflow.Ptr<int32_t>(label);
    const int32_t w = *L.uiWidget_width.Ptr<int32_t>(label);
    const int32_t h = *L.uiWidget_height.Ptr<int32_t>(label);
    const int32_t ml = *L.uiLabel_maxLineCount.Ptr<int32_t>(label);
    if ((ov != 0 && ov != 1) || w < 16 || h < 10 || h > 44 || ml > 1) return;
    if (HasHorizontalAnchor(label)) return;

    Il2CppObject* trans = p_Component_get_transform(label, nullptr);
    if (!metadata::IsUnityObjectAlive(trans)) return;
    Il2CppObject* parentTrans = p_Transform_get_parent(trans, nullptr);
    if (!metadata::IsUnityObjectAlive(parentTrans)) return;

    const Vector3 lp = p_Transform_get_localPosition(trans, nullptr);
    if (!std::isfinite(lp.x) || !std::isfinite(lp.y)) return;

    data::WidgetBox labelBox;
    if (!ReadWidgetBox(label, lp.x, lp.y, labelBox)) return;

    // 1. Find tightest enclosing button/pill/badge UISprite (bgH <= 96 && bgW <= 600)
    //    on parent or direct active siblings.
    Il2CppObject* chosenBg = nullptr;
    data::WidgetBox chosenBgBox{};
    int64_t bestArea = std::numeric_limits<int64_t>::max();

    auto tryBgCandidate = [&](Il2CppObject* sprite, float bx, float by) {
        if (!sprite || sprite == label) return;
        data::WidgetBox cand{};
        if (!ReadWidgetBox(sprite, bx, by, cand)) return;
        if (cand.height <= 0 || cand.height > 96 || cand.width <= 0 || cand.width > 600) return;
        if (cand.width <= labelBox.width + 8) return;
        // Quick enclosure check using pivot-adjusted boxes.
        auto xRange = [](const data::WidgetBox& b, float& x0, float& x1) {
            const int col = ((b.pivot % 3) + 3) % 3;
            x0 = col == 0 ? b.x : (col == 1 ? b.x - b.width * 0.5f : b.x - b.width);
            x1 = x0 + b.width;
        };
        auto yRange = [](const data::WidgetBox& b, float& y0, float& y1) {
            const int row = std::clamp(b.pivot, 0, 8) / 3;
            y0 = row == 0 ? b.y - b.height : (row == 1 ? b.y - b.height * 0.5f : b.y);
            y1 = y0 + b.height;
        };
        float lx0, lx1, ly0, ly1, bx0, bx1, by0, by1;
        xRange(labelBox, lx0, lx1);
        yRange(labelBox, ly0, ly1);
        xRange(cand, bx0, bx1);
        yRange(cand, by0, by1);
        if (bx0 > lx0 + 4.0f || bx1 < lx1 - 4.0f || by0 > ly0 + 4.0f || by1 < ly1 - 4.0f) return;
        const int64_t area = static_cast<int64_t>(cand.width) * static_cast<int64_t>(cand.height);
        if (area < bestArea) {
            bestArea = area;
            chosenBg = sprite;
            chosenBgBox = cand;
        }
    };

    if (Il2CppObject* parentGo = p_Component_get_gameObject(parentTrans, nullptr)) {
        if (Il2CppObject* parentSprite = GetComponentByType(parentGo, g_typeUISprite)) {
            tryBgCandidate(parentSprite, 0.0f, 0.0f);
        }
    }

    const int32_t siblingCount = std::min<int32_t>(p_Transform_get_childCount(parentTrans, nullptr), 16);
    struct ActiveSibling {
        Il2CppObject* trans = nullptr;
        Il2CppObject* go = nullptr;
        Vector3 pos{};
    };
    std::vector<ActiveSibling> siblings;
    siblings.reserve(siblingCount > 0 ? static_cast<size_t>(siblingCount) : 0);

    for (int32_t i = 0; i < siblingCount; ++i) {
        Il2CppObject* sibTrans = p_Transform_GetChild(parentTrans, i, nullptr);
        if (!sibTrans || sibTrans == trans || !metadata::IsUnityObjectAlive(sibTrans)) continue;
        Il2CppObject* sibGo = p_Component_get_gameObject(sibTrans, nullptr);
        if (!metadata::IsUnityObjectAlive(sibGo) || !p_GameObject_get_activeSelf(sibGo, nullptr)) continue;
        const Vector3 sp = p_Transform_get_localPosition(sibTrans, nullptr);
        if (!std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
        siblings.push_back({sibTrans, sibGo, sp});
        if (Il2CppObject* sibSprite = GetComponentByType(sibGo, g_typeUISprite)) {
            tryBgCandidate(sibSprite, sp.x, sp.y);
        }
    }

    if (!chosenBg) return;

    // 2. Collect ALL active sibling UIWidgets (UISprite/UILabel/UITexture/UIWidget)
    //    plus 1-level active child UIWidgets of non-widget sibling sub-containers.
    std::vector<data::WidgetBox> obstacles;
    obstacles.reserve(16);
    constexpr size_t kMaxObstacles = 24;

    for (const auto& sib : siblings) {
        if (obstacles.size() >= kMaxObstacles) break;
        if (Il2CppObject* wComp = GetComponentByType(sib.go, g_typeUIWidget)) {
            if (wComp == chosenBg) continue;
            data::WidgetBox ob{};
            if (ReadWidgetBox(wComp, sib.pos.x, sib.pos.y, ob)) {
                obstacles.push_back(ob);
            }
            continue;
        }
        // Non-widget sibling sub-container (e.g., NumIconNode/text, TalentIcons/TalentIcon_*).
        const int32_t subCount = std::min<int32_t>(p_Transform_get_childCount(sib.trans, nullptr), 8);
        for (int32_t j = 0; j < subCount && obstacles.size() < kMaxObstacles; ++j) {
            Il2CppObject* subTrans = p_Transform_GetChild(sib.trans, j, nullptr);
            if (!metadata::IsUnityObjectAlive(subTrans)) continue;
            Il2CppObject* subGo = p_Component_get_gameObject(subTrans, nullptr);
            if (!metadata::IsUnityObjectAlive(subGo) || !p_GameObject_get_activeSelf(subGo, nullptr)) continue;
            Il2CppObject* subWidget = GetComponentByType(subGo, g_typeUIWidget);
            if (!subWidget || subWidget == chosenBg) continue;
            const Vector3 cp = p_Transform_get_localPosition(subTrans, nullptr);
            if (!std::isfinite(cp.x) || !std::isfinite(cp.y)) continue;
            data::WidgetBox ob{};
            if (ReadWidgetBox(subWidget, sib.pos.x + cp.x, sib.pos.y + cp.y, ob)) {
                obstacles.push_back(ob);
            }
        }
    }

    bool allowRecenter = true;
    if (Il2CppObject* labelGo = p_Component_get_gameObject(label, nullptr)) {
        if ((g_typeTweenPosition && GetComponentByType(labelGo, g_typeTweenPosition)) ||
            (g_typeAnimation && GetComponentByType(labelGo, g_typeAnimation)) ||
            (g_typeAnimator && GetComponentByType(labelGo, g_typeAnimator))) {
            allowRecenter = false;
        }
    }

    const auto res = data::ComputeInnerSpan(labelBox, chosenBgBox, obstacles, allowRecenter);
    outWidth = res.width;
    outOffsetX = res.offsetX;
}

// Computes the tightest horizontal space available to a single-line ResizeFreely(2)
// label inside an enclosing clipped UIPanel or enclosing ancestor UISprite (<= 3 hops).
bool ComputeResizeFreelyLimit(Il2CppObject* label, float& outMaxWidth) {
    outMaxWidth = 0.0f;
    const auto& L = metadata::Layout();
    if (!label || !metadata::IsUnityObjectAlive(label) || !p_Component_get_transform ||
        !p_Transform_get_parent || !p_Transform_get_localPosition || !p_Component_get_gameObject ||
        !L.uiWidget_width || !L.uiWidget_height) {
        return false;
    }

    Il2CppObject* cur = p_Component_get_transform(label, nullptr);
    if (!metadata::IsUnityObjectAlive(cur)) return false;

    const int32_t piv = widgetPivot ? *widgetPivot.Ptr<int32_t>(label) : 4;
    const int col = ((piv % 3) + 3) % 3;

    float relX = 0.0f;
    float relY = 0.0f;
    float bestLimit = 1e9f;
    bool found = false;

    auto applyBounds = [&](float leftBound, float rightBound) {
        if (rightBound <= leftBound) return;
        float avail = 0.0f;
        if (col == 0) {
            avail = rightBound - relX;
        } else if (col == 1) {
            avail = 2.0f * std::min(relX - leftBound, rightBound - relX);
        } else {
            avail = relX - leftBound;
        }
        if (avail >= 40.0f && avail < bestLimit) {
            bestLimit = avail;
            found = true;
        }
    };

    for (int hop = 0; hop < 3; ++hop) {
        const Vector3 lp = p_Transform_get_localPosition(cur, nullptr);
        if (!std::isfinite(lp.x) || !std::isfinite(lp.y)) break;
        relX += lp.x;
        relY += lp.y;
        Il2CppObject* parent = p_Transform_get_parent(cur, nullptr);
        if (!metadata::IsUnityObjectAlive(parent)) break;
        cur = parent;

        Il2CppObject* pGo = p_Component_get_gameObject(parent, nullptr);
        if (!metadata::IsUnityObjectAlive(pGo)) continue;

        if (g_typeUIPanel && panelClipping && panelClipRange) {
            if (Il2CppObject* pPanel = GetComponentByType(pGo, g_typeUIPanel)) {
                const int32_t clipMode = *panelClipping.Ptr<int32_t>(pPanel);
                if (clipMode != 0) {
                    detail_ui::Vec4 cr{};
                    std::memcpy(&cr, panelClipRange.ConstPtr<detail_ui::Vec4>(pPanel), sizeof(cr));
                    float softX = 0.0f;
                    if (panelClipSoftness) {
                        detail_ui::Vec2 cs{};
                        std::memcpy(&cs, panelClipSoftness.ConstPtr<detail_ui::Vec2>(pPanel), sizeof(cs));
                        if (std::isfinite(cs.x) && cs.x > 0.0f) softX = cs.x;
                    }
                    if (std::isfinite(cr.x) && std::isfinite(cr.z) && cr.z >= 80.0f) {
                        const float left = cr.x - cr.z * 0.5f + softX;
                        const float right = cr.x + cr.z * 0.5f - softX;
                        if (relX >= left - 4.0f && relX <= right + 4.0f) {
                            applyBounds(left, right);
                        }
                    }
                }
            }
        }

        if (g_typeUISprite) {
            if (Il2CppObject* pSprite = GetComponentByType(pGo, g_typeUISprite)) {
                data::WidgetBox sp{};
                if (ReadWidgetBox(pSprite, 0.0f, 0.0f, sp) && sp.width >= 80 && sp.height >= 20) {
                    const int sCol = ((sp.pivot % 3) + 3) % 3;
                    const int sRow = std::clamp(sp.pivot, 0, 8) / 3;
                    const float sx0 = sCol == 0 ? 0.0f : (sCol == 1 ? -sp.width * 0.5f : -static_cast<float>(sp.width));
                    const float sx1 = sx0 + sp.width;
                    const float sy0 = sRow == 0 ? -static_cast<float>(sp.height) : (sRow == 1 ? -sp.height * 0.5f : 0.0f);
                    const float sy1 = sy0 + sp.height;
                    if (relX >= sx0 - 4.0f && relX <= sx1 + 4.0f && relY >= sy0 - 4.0f && relY <= sy1 + 4.0f) {
                        const float pad = std::clamp(std::round(static_cast<float>(sp.width) * 0.04f), 4.0f, 12.0f);
                        applyBounds(sx0 + pad, sx1 - pad);
                    }
                }
            }
        }
    }

    if (!found) return false;
    outMaxWidth = bestLimit;
    return true;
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
                for (auto prune = g_trackedLabels.begin(); prune != g_trackedLabels.end();) {
                    if (!metadata::GetUnityCachedPtr(prune->first)) prune = g_trackedLabels.erase(prune);
                    else ++prune;
                }
                if (g_trackedLabels.size() >= kMaxTrackedLabels) return nullptr;
            }
            TrackedLabelInfo info;
            info.cachedPtr = cachedPtr;
            info.hasCustomTextId = ReadCustomLabelTextId(self, info.constTextId);
            hasLiveCustomTextId = info.hasCustomTextId;
            it = g_trackedLabels.emplace(self, std::move(info)).first;
        } else {
            if (it->second.detail) return nullptr;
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
                    data::FitTranslatedLabel(prevSetting, info.hierarchyPath, o.width, o.height, o.overflow, o.maxLineCount,
                                             o.containerWidth, o.containerOffsetX);
                    data::FitTranslatedLabel(nextSetting, path, o.width, o.height, o.overflow, o.maxLineCount,
                                             o.containerWidth, o.containerOffsetX);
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

    LayoutChange::RequestFont(self);

    // 1. Provenance-first styling check (CJK-safe: works for Hanzi, Hangul, Cyrillic, Thai, Latin).
    if (provenByConstText || provenBySetText || provenByHash || isKnownLabelOutput) {
        bool needContainerMeasure = false;
        {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            auto it = g_trackedLabels.find(self);
            if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
                needContainerMeasure = !it->second.origLayout.containerMeasured && !it->second.detail;
            }
        }
        int32_t measuredW = 0;
        float measuredDx = 0.0f;
        if (needContainerMeasure && cfg.enable_text_settings) {
            MeasureContainerSpan(self, hierarchyPath, measuredW, measuredDx);
        }
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
            if (needContainerMeasure) {
                it->second.origLayout.containerMeasured = true;
                it->second.origLayout.containerWidth = measuredW;
                it->second.origLayout.containerOffsetX = measuredDx;
            }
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
        bool needContainerMeasure = false;
        {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            auto it = g_trackedLabels.find(self);
            if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
                needContainerMeasure = !it->second.origLayout.containerMeasured && !it->second.detail;
            }
        }
        int32_t measuredW = 0;
        float measuredDx = 0.0f;
        if (needContainerMeasure && cfg.enable_text_settings) {
            MeasureContainerSpan(self, hierarchyPath, measuredW, measuredDx);
        }
        {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            auto it = g_trackedLabels.find(self);
            if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
                auto& info = it->second;
                if (needContainerMeasure) {
                    info.origLayout.containerMeasured = true;
                    info.origLayout.containerWidth = measuredW;
                    info.origLayout.containerOffsetX = measuredDx;
                }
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

    // 4. Translation misses undo layout only. Composite face selection still runs at outer boundary.
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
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

void Hook_UIPanel_LateUpdate(Il2CppObject* self, const void* method) {
    metadata::TickVersion();
    unity::fonts::EnsureLoaded();
    if (!ShouldDeferPanelMutation()) {
        SweepOnFontGenerationChange();
        FlushPendingQueue();
    }
    texture::Tick();
    monster::PanelTick();
    skill::PanelTick();
    graphics::MaintainMenuFps();
    if (o_UIPanel_LateUpdate) {
        ++t_inPanelLateUpdateDepth;
        o_UIPanel_LateUpdate(self, method);
        --t_inPanelLateUpdateDepth;
    }
    if (!ShouldDeferPanelMutation()) {
        FlushPendingQueue();
    }
}

void Hook_UILabel_OnFill(Il2CppObject* self, void* verts, void* uvs, void* cols, const void* method) {
    ++t_inOnFillDepth;
    if (o_UILabel_OnFill) o_UILabel_OnFill(self, verts, uvs, cols, method);
    --t_inOnFillDepth;
}

bool Hook_UIWidget_UpdateGeometry(Il2CppObject* self, int32_t frame, const void* method) {
    if (!o_UIWidget_UpdateGeometry) return false;
    const uint64_t genBefore = t_onFontChangedGen;
    const bool ret = o_UIWidget_UpdateGeometry(self, frame, method);
    if (self && t_onFontChangedGen != genBefore) {
        // Dynamic font atlas rebuilt during UpdateGeometry/OnFill; UIWidget::UpdateGeometry
        // clears mChanged=false afterward, which can freeze stale UVs unless re-marked.
        if (widgetChanged && metadata::IsUnityObjectAlive(self)) {
            *widgetChanged.Ptr<bool>(self) = true;
        }
        if (void* id = metadata::GetUnityCachedPtr(self)) {
            QueuePendingFlush(self, id, /*rebindFont=*/false, /*dirty=*/true);
        }
        return true;
    }
    return ret;
}

void Hook_UILabel_OnFontChanged(Il2CppObject* font, const void* method) {
    ++t_onFontChangedGen;
    if (o_UILabel_OnFontChanged) o_UILabel_OnFontChanged(font, method);
}

// Non-destructive OnDisable: only prune entries whose native Unity object is gone.
// Preserves layout, custom font bindings, and committed detail rows across UI transitions.
void Hook_UILabel_OnDisable(Il2CppObject* self, const void* method) {
    if (self && !metadata::GetUnityCachedPtr(self)) {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        g_trackedLabels.erase(self);
    }
    if (o_UILabel_OnDisable) o_UILabel_OnDisable(self, method);
}

struct LayoutTrace {
    std::string path;
    const char* source = "stock";
    int id = 0;
    int entry = -1, before = -1, after = -1, original = -1;
    int containerW = 0;
    float containerDx = 0.0f;
    bool bound = false;

    void emit(Il2CppObject* label) const {
        int screen;
        if (path.find("ViewUnitTop/") != path.npos && path.find("FilterTab/") != path.npos) screen = 0;
        else if (path.find("ViewShop/") != path.npos && path.find("Tab") != path.npos) screen = 1;
        else if (path.find("PartsStoryPlate") != path.npos || path.find("storyTitleLabel") != path.npos ||
                 path.find("storyDetailLabel") != path.npos || path.find("EventStory") != path.npos) screen = 2;
        else if (path.find("PartsFooter/") != path.npos || path.find("BottomRightAnchor/") != path.npos) screen = 3;
        else if (path.find("ViewMenuTop/") != path.npos) screen = 4;
        else if (path.find("GUIGroup_Weak/") != path.npos) screen = 5;
        else if (path.find("ChallengeInfo/") != path.npos) screen = 6;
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
            static std::array<std::unordered_set<size_t>, 7> seen;
            std::lock_guard<std::mutex> lock(mutex);
            auto& bucket = seen[screen];
            if (bucket.size() >= 64) return;
            size_t hash = std::hash<std::string>{}(path + source);
            for (int n : {original, entry, before, after, size, processed, width, overflow, spacing, id, containerW})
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
                   "pre=%d post=%d final=%d mFinalFontSize=%d font=%s custom=%d overflow=%d spacingX=%d "
                   "width=%d containerW=%d containerDx=%.1f",
                   path.c_str(), key.empty() ? "-" : key.c_str(), source, id, original,
                   setting.hasFontSize ? setting.fontSize : -1, entry, before, after, size, processed,
                   name.empty() ? "-" : name.c_str(), int(bound), overflow, spacing, width,
                   containerW, containerDx);
    }
};

void Hook_UILabel_ProcessText2(Il2CppObject* self, bool legacyMode, bool full, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_UILabel_ProcessText2) o_UILabel_ProcessText2(self, legacyMode, full, method);
        return;
    }
    LayoutChange changes(self);
    const auto& L = metadata::Layout();
    auto cached = changes.identity;
    auto read = [&](FieldOffset f) { return cached && f ? *f.Ptr<int32_t>(self) : -1; };
    auto font = [&] { return cached && L.uiLabel_trueTypeFont ? *L.uiLabel_trueTypeFont.Ptr<void*>(self) : nullptr; };

    // Committed Skill/Monster detail row self-healing path: keep detail font & layout
    // intact across OnEnable/animation re-layouts without entering general translation.
    if (cached) {
        bool isCommittedDetail = false;
        {
            std::lock_guard<std::mutex> lock(g_trackedMutex);
            auto it = g_trackedLabels.find(self);
            if (it != g_trackedLabels.end() && it->second.cachedPtr == cached && it->second.detail) {
                isCommittedDetail = true;
                auto& info = it->second;
                const auto curStr = LabelText(self);
                if (curStr == info.lastAppliedText &&
                    info.detail->generation == unity::fonts::Generation()) {
                    if (ApplyLayoutPodFields(self, info, info.detail->setting)) {
                        if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(self) = true;
                    }
                    if (Direct(self) != info.detail->face) {
                        LayoutChange::RequestFont(self);
                    }
                }
            }
        }
        if (isCommittedDetail) {
            if (!o_UILabel_ProcessText2) return;
            const int preSize = read(L.uiLabel_fontSize);
            const int preWidth = read(L.uiWidget_width);
            const int preOverflow = read(L.uiLabel_overflow);
            const void* preFace = font();
            o_UILabel_ProcessText2(self, legacyMode, full, method);
            if (cached == metadata::GetUnityCachedPtr(self)) {
                const bool drifted = preSize != read(L.uiLabel_fontSize) ||
                                     preWidth != read(L.uiWidget_width) ||
                                     preOverflow != read(L.uiLabel_overflow) ||
                                     preFace != font();
                if (drifted) {
                    std::lock_guard<std::mutex> lock(g_trackedMutex);
                    auto it = g_trackedLabels.find(self);
                    if (it != g_trackedLabels.end() && it->second.cachedPtr == cached && it->second.detail &&
                        LabelText(self) == it->second.lastAppliedText &&
                        it->second.detail->generation == unity::fonts::Generation()) {
                        if (ApplyLayoutPodFields(self, it->second, it->second.detail->setting)) {
                            if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(self) = true;
                            LayoutChange::Request(self);
                        }
                        if (Direct(self) != it->second.detail->face) {
                            LayoutChange::RequestFont(self);
                        }
                    }
                }
            }
            return;
        }
    }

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
    const bool faceDrifted = beforeFont != font();
    const bool drift = record.before != record.after || faceDrifted ||
                       overflow != read(L.uiLabel_overflow) || spacing != read(L.uiLabel_spacingX);
    if (faceDrifted) LayoutChange::RequestFont(self);

    // Rule 2.2: Post-ProcessText ResizeFreely(2) container-overflow guard.
    // Fires strictly when a single-line translated ResizeFreely label genuinely
    // overflows an enclosing clipped UIPanel or ancestor UISprite frame.
    bool checkResizeOverflow = false;
    std::string resizePath;
    if (labelCalculatedSize && L.uiLabel_overflow && L.uiWidget_width &&
        read(L.uiLabel_overflow) == 2 && config::Snapshot().enable_text_settings) {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(self);
        if (it != g_trackedLabels.end() && it->second.cachedPtr == cached) {
            const auto& info = it->second;
            if (info.isTranslated && !info.detail && info.origLayout.valid &&
                !info.origLayout.overflowGuarded && info.origLayout.overflow == 2 &&
                info.origLayout.height <= 36 && info.origLayout.maxLineCount <= 1 &&
                info.lastAppliedText.find('\n') == std::string::npos &&
                info.hierarchyPath != "story_dialogue" && info.hierarchyPath != "story_name") {
                checkResizeOverflow = true;
                resizePath = info.hierarchyPath;
            }
        }
    }
    if (checkResizeOverflow && cached == metadata::GetUnityCachedPtr(self)) {
        data::TextSetting explicitRule;
        data::TranslationStore::Instance().GetTextSetting(resizePath, explicitRule);
        if (!explicitRule.hasOverflow) {
            detail_ui::Vec2 calc{};
            std::memcpy(&calc, labelCalculatedSize.ConstPtr<detail_ui::Vec2>(self), sizeof(calc));
            float maxAvail = 0.0f;
            if (std::isfinite(calc.x) && ComputeResizeFreelyLimit(self, maxAvail) &&
                calc.x > maxAvail + 2.0f && maxAvail >= 40.0f &&
                cached == metadata::GetUnityCachedPtr(self)) {
                const int32_t clampedW = static_cast<int32_t>(std::floor(maxAvail));
                std::lock_guard<std::mutex> lock(g_trackedMutex);
                auto it = g_trackedLabels.find(self);
                if (it != g_trackedLabels.end() && it->second.cachedPtr == cached && !it->second.detail) {
                    *L.uiWidget_width.Ptr<int32_t>(self) = clampedW;
                    *L.uiLabel_overflow.Ptr<int32_t>(self) = 0; // ShrinkContent
                    if (L.uiLabel_maxLineCount) *L.uiLabel_maxLineCount.Ptr<int32_t>(self) = 1;
                    if (L.uiLabel_overflowEllipsis) *L.uiLabel_overflowEllipsis.Ptr<bool>(self) = false;
                    if (L.uiLabel_shouldBeProcessed) *L.uiLabel_shouldBeProcessed.Ptr<bool>(self) = true;
                    it->second.origLayout.overflowGuarded = true;
                    it->second.hasAppliedSettings = true;
                    LayoutChange::Request(self);
                }
            }
        }
    }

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
        if (info.origLayout.valid) {
            record.original = info.origLayout.fontSize;
            record.containerW = info.origLayout.containerWidth;
            record.containerDx = info.origLayout.containerOffsetX;
        }
        record.bound = unity::fonts::IsCustom(font());
    }
    if (cached == metadata::GetUnityCachedPtr(self)) record.emit(self);
}

void Hook_UILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    if (!metadata::IsUnityObjectAlive(self)) {
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    LayoutChange changes(self);
    if (IsStoryLabel(self)) {
        LayoutChange::RequestFont(self);
        if (o_UILabel_set_text) o_UILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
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

// Rule 1: Universal Japanese kinsoku bypass across ALL CustomUILabels.
// Never run JP-width line-breaking on non-Japanese text (replaces PR #40's
// single-path /Label_charaDetail BioWrapScope).
Il2CppString* Hook_TextUtil_CorrectIllegalCharacters(Il2CppObject* label, Il2CppString* str, const void* method) {
    if (str && str->length > 0 && !utf::ContainsJapanese(api::StringToUtf8(str))) {
        return str;
    }
    return o_TextUtil_CorrectIllegalCharacters ? o_TextUtil_CorrectIllegalCharacters(label, str, method) : str;
}

struct KinsokuBypassScope {
    Il2CppObject* label;
    void* identity = nullptr;

    KinsokuBypassScope(Il2CppObject* self, bool shouldBypass) : label(self) {
        if (!shouldBypass || !correctIllegalCharacters || !self ||
            self->klass != metadata::Layout().customUILabelClass ||
            !*correctIllegalCharacters.Ptr<bool>(self)) return;
        const auto ptr = metadata::GetUnityCachedPtr(self);
        if (!ptr) return;
        identity = ptr;
        *correctIllegalCharacters.Ptr<bool>(self) = false;
    }

    KinsokuBypassScope(Il2CppObject* self, Il2CppString* value)
        : KinsokuBypassScope(self, value && value->length > 0 && !utf::ContainsJapanese(api::StringToUtf8(value))) {}

    ~KinsokuBypassScope() {
        if (identity && metadata::GetUnityCachedPtr(label) == identity)
            *correctIllegalCharacters.Ptr<bool>(label) = true;
    }
};

void Hook_CustomUILabel_set_text(Il2CppObject* self, Il2CppString* value, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    if (!metadata::IsUnityObjectAlive(self)) {
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    LayoutChange changes(self);
    if (IsStoryLabel(self)) {
        LayoutChange::RequestFont(self);
        if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
        return;
    }
    const auto& L = metadata::Layout();
    Il2CppString* curText = L.uiLabel_text ? *L.uiLabel_text.Ptr<Il2CppString*>(self) : nullptr;
    if (!value || value->length <= 0) ReleaseDetailRow(self);
    else {
        if (Il2CppString* newText = EvaluateLabelText(self, value, true)) {
            value = newText;
        }
    }
    if (curText && value && api::StringsEqual(curText, value)) return;
    KinsokuBypassScope wrap(self, value);
    if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(self, value, method);
}

void Hook_CustomUILabel_SetText(Il2CppObject* self, Il2CppString* str, void* args, const void* method) {
    if (LabelScope::Guarded(self)) {
        if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(self, str, args, method);
        return;
    }
    LayoutChange changes(self);
    if (metadata::IsUnityObjectAlive(self) && args && str && str->length > 0 && !IsStoryLabel(self)) {
        auto& store = data::TranslationStore::Instance();
        const std::string strUtf8 = api::StringToUtf8(str);
        bool isTranslatedTemplate =
            (str == t_lastConstText.returnedPtr && t_lastConstText.wasTranslated) ||
            (!strUtf8.empty() && store.WasTranslatedOutput(strUtf8));
        bool templateIsNonJp = !strUtf8.empty() && !utf::ContainsJapanese(strUtf8);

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
                    templateIsNonJp = !utf::ContainsJapanese(candidate);
                }
            }
        }

        SetTextScope scope{self, isTranslatedTemplate};
        struct ScopeGuard {
            SetTextScope* prev;
            explicit ScopeGuard(SetTextScope* next) : prev(t_setTextScope) { t_setTextScope = next; }
            ~ScopeGuard() { t_setTextScope = prev; }
        } guard(&scope);
        KinsokuBypassScope wrap(self, isTranslatedTemplate && templateIsNonJp);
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

// Rule 3.1: Universal PartsHeaderBackButton.SetTitleText(string) hook.
// Prevents Cygames's 2-label drop-cap splitter ("メ" + "ニュー" -> "メNew"),
// respects TitleLabel_2nd's live NGUI anchor to TitleLabel (never mutates
// localPosition), caps title & underLine clear of SlideRight HUD (min_gx=-114),
// and restores per-instance snapshot cleanly on untranslated JP reuse.
void InvokeUpdateAnchors(Il2CppObject* rect) {
    if (!rectUpdateAnchors || !api::il2cpp_runtime_invoke || !metadata::IsUnityObjectAlive(rect)) return;
    Il2CppObject* err = nullptr;
    api::il2cpp_runtime_invoke(rectUpdateAnchors, rect, nullptr, &err);
}

void Hook_PartsHeader_SetTitleText(Il2CppObject* self, Il2CppString* rawTitle, const void* method) {
    const auto& L = metadata::Layout();
    auto forwardNative = [&] {
        if (o_PartsHeader_SetTitleText) o_PartsHeader_SetTitleText(self, rawTitle, method);
    };

    if (!self || !metadata::IsUnityObjectAlive(self) || !hdrTitleLabel || !hdrTitleLabel2nd ||
        !hdrUnderLine || !L.uiWidget_width || !L.uiLabel_overflow || !rectRightAnchor || !anchorAbsolute) {
        return forwardNative();
    }

    void* headerPtr = metadata::GetUnityCachedPtr(self);
    Il2CppObject* titleLbl = *hdrTitleLabel.Ptr<Il2CppObject*>(self);
    Il2CppObject* title2Lbl = *hdrTitleLabel2nd.Ptr<Il2CppObject*>(self);
    Il2CppObject* underLine = *hdrUnderLine.Ptr<Il2CppObject*>(self);
    if (!headerPtr || !metadata::IsUnityObjectAlive(titleLbl) ||
        !metadata::IsUnityObjectAlive(title2Lbl) || !metadata::IsUnityObjectAlive(underLine)) {
        return forwardNative();
    }
    Il2CppObject* rightAp = *rectRightAnchor.Ptr<Il2CppObject*>(title2Lbl);
    if (!rightAp) return forwardNative();

    auto restoreIfModified = [&] {
        HeaderSnapshot snap{};
        bool shouldRestore = false;
        {
            std::lock_guard<std::mutex> lock(g_headerMutex);
            auto it = g_headerSnapshots.find(headerPtr);
            if (it != g_headerSnapshots.end() && it->second.modified) {
                snap = it->second;
                it->second.modified = false;
                shouldRestore = true;
            }
        }
        if (!shouldRestore) return;
        *L.uiWidget_width.Ptr<int32_t>(titleLbl) = snap.origTitleWidth;
        *anchorAbsolute.Ptr<int32_t>(rightAp) = snap.origTitle2RightAbs;
        *L.uiLabel_overflow.Ptr<int32_t>(title2Lbl) = snap.origTitle2Overflow;
        *L.uiWidget_width.Ptr<int32_t>(underLine) = snap.origUnderLineWidth;
        InvokeUpdateAnchors(title2Lbl);
        MarkWidgetChanged(titleLbl);
        MarkWidgetChanged(title2Lbl);
        MarkWidgetChanged(underLine);
    };

    const auto cfg = config::Snapshot();
    if (!cfg.enable_ui_translation || !rawTitle || rawTitle->length <= 0) {
        restoreIfModified();
        return forwardNative();
    }

    // Collapse embedded newlines and double spaces for header lookup.
    std::string normalized;
    {
        const std::string raw = api::StringToUtf8(rawTitle);
        normalized.reserve(raw.size());
        bool prevSpace = false;
        for (char c : raw) {
            if (c == '\r') continue;
            if (c == '\n' || c == ' ') {
                if (!prevSpace && !normalized.empty()) normalized.push_back(' ');
                prevSpace = true;
            } else {
                normalized.push_back(c);
                prevSpace = false;
            }
        }
        while (!normalized.empty() && normalized.back() == ' ') normalized.pop_back();
    }
    if (normalized.empty()) {
        restoreIfModified();
        return forwardNative();
    }

    auto& store = data::TranslationStore::Instance();
    std::string finalTitle;
    bool useTranslated = false;

    if (store.WasTranslatedOutput(normalized) || !utf::ContainsJapanese(normalized)) {
        finalTitle = normalized;
        useTranslated = true;
    } else {
        std::string cand;
        if ((store.TranslateUIPath("*", normalized, cand) ||
             (cfg.ui_regex && modules::Builtins().Regex().Translate(normalized, cand, LookupCapture)) ||
             (story::AllowUiFallback() && store.TranslateStoryFallback(normalized, cand))) &&
            !cand.empty() && !text::HasIntroducedPlaceholder(normalized, cand)) {
            finalTitle = std::move(cand);
            useTranslated = true;
        }
    }

    if (!useTranslated) {
        restoreIfModified();
        return forwardNative();
    }

    HeaderSnapshot snap{};
    {
        std::lock_guard<std::mutex> lock(g_headerMutex);
        if (g_headerSnapshots.size() >= 64) {
            g_headerSnapshots.clear();
        }
        auto [it, inserted] = g_headerSnapshots.try_emplace(headerPtr);
        if (inserted) {
            it->second.origTitleWidth = *L.uiWidget_width.Ptr<int32_t>(titleLbl);
            it->second.origTitle2Overflow = *L.uiLabel_overflow.Ptr<int32_t>(title2Lbl);
            it->second.origTitle2RightAbs = *anchorAbsolute.Ptr<int32_t>(rightAp);
            it->second.origUnderLineWidth = *L.uiWidget_width.Ptr<int32_t>(underLine);
        }
        it->second.modified = true;
        snap = it->second;
    }

    Il2CppString* emptyStr = api::Utf8ToString("");
    Il2CppString* titleStr = api::Utf8ToString(finalTitle);
    if (!emptyStr || !titleStr) {
        restoreIfModified();
        return forwardNative();
    }

    // 1. Collapse TitleLabel so TitleLabel_2nd's live leftAnchor (TitleLabel@1.0+0)
    //    slides cleanly to TitleLabel's left edge on BOTH PartsBackButton & PartsTitleOnly.
    *L.uiWidget_width.Ptr<int32_t>(titleLbl) = 0;
    if (titleLbl->klass == L.customUILabelClass && o_CustomUILabel_set_text) {
        o_CustomUILabel_set_text(titleLbl, emptyStr, nullptr);
    } else if (o_UILabel_set_text) {
        o_UILabel_set_text(titleLbl, emptyStr, nullptr);
    }
    MarkWidgetChanged(titleLbl);

    // 2. Cap TitleLabel_2nd rightAnchor.absolute & underLine clear of SlideRight HUD (min_gx = -114.0).
    //    PartsBackButton: TitleLabel gx=-555, underLine gx=-560 -> maxTitleW=395, maxUnderLineW=430.
    //    PartsTitleOnly:  TitleLabel gx=-564, underLine gx=-636 -> maxTitleW=360, maxUnderLineW=505.
    const bool isTitleOnly = (snap.origTitle2RightAbs > 0 && snap.origTitle2RightAbs <= 400);
    const int32_t maxTitleW = std::min<int32_t>(snap.origTitle2RightAbs > 0 ? snap.origTitle2RightAbs : 395, 395);
    const int32_t maxUnderLineW = isTitleOnly ? 505 : 430;

    *anchorAbsolute.Ptr<int32_t>(rightAp) = maxTitleW;
    *L.uiWidget_width.Ptr<int32_t>(title2Lbl) = maxTitleW;
    *L.uiLabel_overflow.Ptr<int32_t>(title2Lbl) = 0; // ShrinkContent
    if (L.uiLabel_overflowEllipsis) *L.uiLabel_overflowEllipsis.Ptr<bool>(title2Lbl) = false;
    InvokeUpdateAnchors(title2Lbl);

    store.RecordTranslatedOutput(finalTitle);
    {
        LayoutChange changes(title2Lbl);
        EvaluateLabelText(title2Lbl, titleStr, true);
        KinsokuBypassScope wrap(title2Lbl, titleStr);
        if (title2Lbl->klass == L.customUILabelClass && o_CustomUILabel_set_text) {
            o_CustomUILabel_set_text(title2Lbl, titleStr, nullptr);
        } else if (o_UILabel_set_text) {
            o_UILabel_set_text(title2Lbl, titleStr, nullptr);
        }
        // Re-assert capped width & ShrinkContent in case native set_text touched them.
        *anchorAbsolute.Ptr<int32_t>(rightAp) = maxTitleW;
        *L.uiWidget_width.Ptr<int32_t>(title2Lbl) = maxTitleW;
        *L.uiLabel_overflow.Ptr<int32_t>(title2Lbl) = 0;
        LayoutChange::Request(title2Lbl);
    }

    // 3. Size underLine using the post-font-binding printed width, clamped below SlideRight.
    if (!metadata::IsUnityObjectAlive(title2Lbl) || !metadata::IsUnityObjectAlive(underLine)) return;
    float printedW = 0.0f;
    if (labelGetPrintedSize && api::il2cpp_runtime_invoke && api::il2cpp_object_unbox) {
        Il2CppObject* err = nullptr;
        if (Il2CppObject* box = api::il2cpp_runtime_invoke(labelGetPrintedSize, title2Lbl, nullptr, &err);
            !err && box) {
            if (const auto* sz = static_cast<const detail_ui::Vec2*>(api::il2cpp_object_unbox(box));
                sz && std::isfinite(sz->x) && sz->x > 0.0f) {
                printedW = sz->x;
            }
        }
    }
    if (printedW <= 0.0f && labelCalculatedSize) {
        detail_ui::Vec2 calc{};
        std::memcpy(&calc, labelCalculatedSize.ConstPtr<detail_ui::Vec2>(title2Lbl), sizeof(calc));
        if (std::isfinite(calc.x) && calc.x > 0.0f) printedW = calc.x;
    }
    printedW = std::min<float>(printedW, static_cast<float>(maxTitleW));

    const int32_t leftOff = hdrLeftOffset ? *hdrLeftOffset.Ptr<int32_t>(self) : (isTitleOnly ? 72 : 5);
    const int32_t rightOff = hdrRightOffset ? *hdrRightOffset.Ptr<int32_t>(self) : 32;
    const int32_t minUnderLineW = std::min<int32_t>(snap.origUnderLineWidth > 0 ? snap.origUnderLineWidth : 160, 160);
    const int32_t desiredUlW = leftOff + static_cast<int32_t>(std::ceil(printedW)) + rightOff;
    *L.uiWidget_width.Ptr<int32_t>(underLine) = std::clamp<int32_t>(desiredUlW, minUnderLineW, maxUnderLineW);
    MarkWidgetChanged(underLine);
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
           p_Transform_set_localPosition && labelMarkChanged &&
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
    auto identity = metadata::GetUnityCachedPtr(label);
    if (!identity) return nullptr;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        if (auto it = g_trackedLabels.find(label);
            it != g_trackedLabels.end() && it->second.cachedPtr == identity) {
            return ResolveStockLocked(label, it->second);
        }
    }
    auto cur = Direct(label);
    return (cur && !unity::fonts::IsCustom(cur)) ? cur : nullptr;
}

// Restores layout and stock font ONLY for committed Skill/Monster detail rows.
// Never touches ordinary UI labels, and executes all Unity calls outside locks.
void ReleaseDetailRow(void* object) {
    auto label = static_cast<Il2CppObject*>(object);
    if (!label) return;
    TrackedLabelInfo extracted;
    bool hadDetail = false;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(label);
        if (it != g_trackedLabels.end() && it->second.detail.has_value()) {
            extracted = std::move(it->second);
            g_trackedLabels.erase(it);
            hadDetail = true;
        }
    }
    if (!hadDetail) return;
    LabelScope guard(label);
    RestoreLayout(label, extracted);
    if (!guard.Current()) return;
    if (extracted.appliedFont.handle) {
        auto stock = extracted.stockFont.get();
        if (metadata::IsUnityObjectAlive(stock) && Direct(label) != stock) {
            InvokeFace(label, stock);
        }
    }
}

RowResult CommitDetailRow(void* object, const LabelScope& scope, const std::string& expected,
                          const DetailRow& style, const std::function<bool()>& owns) {
    auto label = static_cast<Il2CppObject*>(object);
    const auto& l = metadata::Layout();
    auto valid = [&] {
        return scope.Current() && owns() && metadata::IsUnityObjectAlive(label) &&
               !unity::fonts::Loading() && style.generation == unity::fonts::Generation() &&
               Supported(label) && !expected.empty() && LabelText(label) == expected &&
               detail_ui::Read<int>(label, detail_ui::fontStyle) == style.fontStyle;
    };
    auto fail = [&]() -> RowResult {
        if (scope.Current()) ReleaseDetailRow(label);
        return {0, 0, !scope.Current()};
    };
    if (!valid() || !style.stock || !style.face || OriginalFace(label) != style.stock) return fail();

    auto identity = metadata::GetUnityCachedPtr(label);
    auto targetFace = static_cast<Il2CppObject*>(style.face);
    auto stockFace = static_cast<Il2CppObject*>(style.stock);

    TrackedLabelInfo info;
    info.cachedPtr = identity;
    info.detail = style;
    info.lastAppliedText = expected;
    info.isTranslated = true;
    info.provenance = "detail";
    if (!info.stockFont.reset(stockFace)) return fail();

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
    if (baseline.rawSize != style.nativeSize ||
        (!rule.hasSpacingX && x != style.nativeX) || (!rule.hasSpacingY && y != style.nativeY)) {
        return fail();
    }

    // Bind custom face lock-free via set_trueTypeFont when needed.
    if (Direct(label) != targetFace) {
        if (!setFace || (unity::fonts::IsCustom(targetFace) && !info.appliedFont.reset(targetFace))) return fail();
        LabelScope faceGuard(label);
        const bool ok = InvokeFace(label, targetFace);
        if (!faceGuard.Current() || !ok || !valid() || Direct(label) != targetFace) {
            if (scope.Current() && metadata::IsUnityObjectAlive(stockFace) && Direct(label) != stockFace) {
                LabelScope restoreGuard(label);
                InvokeFace(label, stockFace);
            }
            return fail();
        }
        info.appliedFontGen = style.generation;
    } else if (unity::fonts::IsCustom(targetFace)) {
        if (!info.appliedFont.reset(targetFace)) return fail();
        info.appliedFontGen = style.generation;
    }

    // Apply layout + baseline-relative Y offset outside tracking mutex.
    ApplyTextSettingsToLabel(label, info, true);
    if (!scope.Current()) return fail();
    const float ownedY = info.ownedY;
    const auto parent = info.parent;
    const auto child = info.child;
    const bool positioned = info.hasAppliedOffset;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        g_trackedLabels.insert_or_assign(label, std::move(info));
    }
    if (!positioned) return fail();
    if (!valid() || !MarkWidgetChanged(label) || !valid()) return fail();

    // Probe printed size (runs ProcessText synchronously even on cold-open Monster labels).
    Il2CppObject* error = nullptr;
    auto box = api::il2cpp_runtime_invoke(detail_ui::getPrintedSize, label, nullptr, &error);
    auto size = !error && box ? static_cast<const detail_ui::Vec2*>(api::il2cpp_object_unbox(box)) : nullptr;
    const bool sizeOk = size && std::isfinite(size->x) && std::isfinite(size->y);
    const float width = sizeOk ? size->x : 0.0f;

    // Unconditionally verify that our written face, layout fields, and Y offset stuck.
    bool stillTracked = false;
    {
        std::lock_guard<std::mutex> lock(g_trackedMutex);
        auto it = g_trackedLabels.find(label);
        stillTracked = it != g_trackedLabels.end() && it->second.cachedPtr == identity &&
                       it->second.detail.has_value();
    }
    if (!valid() || !stillTracked || Direct(label) != targetFace ||
        detail_ui::Read<int>(label, l.uiLabel_fontSize) != rule.fontSize ||
        detail_ui::Read<int>(label, l.uiWidget_width) != rule.width ||
        detail_ui::Read<int>(label, l.uiLabel_overflow) != rule.overflow) {
        return fail();
    }
    trans = p_Component_get_transform(label, nullptr);
    if (metadata::GetUnityCachedPtr(trans) != child ||
        metadata::GetUnityCachedPtr(p_Transform_get_parent(trans, nullptr)) != parent ||
        !(std::abs(p_Transform_get_localPosition(trans, nullptr).y - ownedY) < 0.001f)) {
        return fail();
    }
    LabelLayoutSnapshot actual;
    CaptureLayout(label, actual);
    if ((actual.useFloatSpacing ? actual.fractionalX : actual.spacingX) != style.nativeX ||
        (actual.useFloatSpacing ? actual.fractionalY : actual.spacingY) != style.nativeY ||
        actual.height != rule.height || actual.maxLineCount != 1 || actual.alignment != rule.alignment ||
        actual.overflowEllipsis) {
        return fail();
    }

    const bool shouldProcess = detail_ui::Read<bool>(label, l.uiLabel_shouldBeProcessed, true);
    const int finalSize = detail_ui::Read<int>(label, detail_ui::finalFontSize);
    if (sizeOk && !shouldProcess && finalSize > 0) {
        return {finalSize, width, false};
    }

    // If the dialog is still inactive on cold open and NGUI deferred ProcessText,
    // leave mShouldBeProcessed=true so Hook_UILabel_ProcessText2 renders & self-heals
    // upon OnEnable instead of tripping a false RestoreNative() rollback.
    if (!ActiveLabel(label)) {
        if (l.uiLabel_shouldBeProcessed) *l.uiLabel_shouldBeProcessed.Ptr<bool>(label) = true;
        static thread_local int deferLogs = 0;
        if (deferLogs < 16) {
            ++deferLogs;
            log::Debug("[Detail] inactive-defer sizeOk=%d shouldProcess=%d final=%d requested=%d",
                       int(sizeOk), int(shouldProcess), finalSize, rule.fontSize);
        }
        return {rule.fontSize, width, false};
    }
    return fail();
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
        if (state.info.appliedFont.handle) {
            auto stock = state.info.stockFont.get();
            if (metadata::IsUnityObjectAlive(stock) && Direct(label) != stock) {
                LabelScope guard(label);
                InvokeFace(label, stock);
            }
            state.info.appliedFont.reset();
            state.info.appliedFontGen = 0;
        }
    }
}

namespace {
using SearchFn = bool (*)(void*, Il2CppString*, Il2CppString*, const MethodInfo*);
SearchFn originalSearch = nullptr;
bool MatchUnit(void* self, Il2CppString* unit, Il2CppString* keyword, const MethodInfo* method) {
    if (!originalSearch) return false;
    if (originalSearch(self, unit, keyword, method)) return true;
    return self && unit && keyword && modules::Builtins().Aliases().Matches(
        api::StringToUtf8(unit), api::StringToUtf8(keyword));
}
bool BindSearch() {
    if (!api::il2cpp_method_get_param_name) return false;
    // A name alone is insufficient. Verify the predicate, owner, argument order and roles.
    for (auto ns : {"Elements", ""}) {
        auto owner = api::GetClass("Assembly-CSharp.dll", ns, "UnitSearch");
        if (!owner) continue;
        auto method = api::ResolveDeclaredInstance(owner, "IsMatch", "System.Boolean",
                                                   {"System.String", "System.String"});
        if (!method) continue;
        auto a = api::il2cpp_method_get_param_name(method, 0);
        auto b = api::il2cpp_method_get_param_name(method, 1);
        if (!a || !b || std::strcmp(a, "unitName") || std::strcmp(b, "keyword")) continue;
        auto ptr = api::GetMethodPointer(method);
        if (ptr) return hook::Install(ptr, reinterpret_cast<void*>(&MatchUnit),
                                      reinterpret_cast<void**>(&originalSearch), "UnitSearch.IsMatch");
    }
    return false;
}
void LoadTextModules() {
    auto read = [](const char* file, std::streamoff limit = 8 * 1024 * 1024) {
        std::ifstream in(config::GetTranslationsDirectory() + "/" + file, std::ios::binary | std::ios::ate);
        if (!in || in.tellg() > limit) return std::string{};
        in.seekg(0);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto& r = modules::Builtins();
    auto cfg = config::Snapshot();
    r.Regex().enabled = cfg.ui_regex && cfg.ui_regex_valid;
    r.Aliases().enabled = cfg.unit_search_alias && cfg.unit_search_alias_valid;
    r.Regex().Load(read("ui_regex.json", modules::UiRegex::MaxFile));
    if (r.Aliases().Load(read("unit_aliases.json")) && r.Aliases().enabled)
        r.Aliases().bound = BindSearch();
    log::Info("[Modules] ui_regex loaded=%d alias data=%d search bound=%d",
              r.Regex().Loaded(), r.Aliases().Loaded(), r.Aliases().bound);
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
    p_Transform_get_childCount = reinterpret_cast<GetChildCountFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount", 0));
    p_Transform_GetChild = reinterpret_cast<GetChildFn>(
        api::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", 1));

    auto label = api::GetClass("Assembly-CSharp.dll", "", "UILabel");
    auto widget = api::GetClass("Assembly-CSharp.dll", "", "UIWidget");
    auto sprite = api::GetClass("Assembly-CSharp.dll", "", "UISprite");
    auto uiPanel = api::GetClass("Assembly-CSharp.dll", "", "UIPanel");
    auto uiRect = api::GetClass("Assembly-CSharp.dll", "", "UIRect");
    auto gameObject = api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject");
    g_uiLabelClass = label;
    g_uiWidgetClass = widget;
    g_uiSpriteClass = sprite;
    g_uiPanelClass = uiPanel;
    g_typeUIWidget = CacheSystemType(widget);
    g_typeUISprite = CacheSystemType(sprite);
    g_typeUIPanel = CacheSystemType(uiPanel);
    g_typeTweenPosition = CacheSystemType(api::GetClass("Assembly-CSharp.dll", "", "TweenPosition"));
    g_typeAnimation = CacheSystemType(api::GetClass("UnityEngine.AnimationModule.dll", "UnityEngine", "Animation"));
    g_typeAnimator = CacheSystemType(api::GetClass("UnityEngine.AnimationModule.dll", "UnityEngine", "Animator"));
    goGetComponentByType = api::Resolve(gameObject, "GetComponent", false, "UnityEngine.Component", {"System.Type"});
    rectUpdateAnchors = api::Resolve(uiRect ? uiRect : widget, "UpdateAnchors", false, "System.Void", {});
    labelGetPrintedSize = api::Resolve(label, "get_printedSize", false, "UnityEngine.Vector2", {});

    widgetChanged = metadata::TypedField(widget, "mChanged", "System.Boolean");
    widgetPivot = metadata::TypedField(widget, "mPivot", "UIWidget+Pivot");
    if (!widgetPivot) widgetPivot = metadata::TypedField(widget, "mPivot", "UIWidget.Pivot");
    labelCalculatedSize = metadata::TypedField(label, "mCalculatedSize", "UnityEngine.Vector2");
    panelClipRange = metadata::TypedField(uiPanel, "mClipRange", "UnityEngine.Vector4");
    panelClipSoftness = metadata::TypedField(uiPanel, "mClipSoftness", "UnityEngine.Vector2");
    panelClipping = metadata::TypedField(uiPanel, "mClipping", "UIDrawCall+Clipping");
    if (!panelClipping) panelClipping = metadata::TypedField(uiPanel, "mClipping", "UIDrawCall.Clipping");

    if (auto* rectOwner = uiRect ? uiRect : widget) {
        rectLeftAnchor = metadata::ResolveField(rectOwner, {"leftAnchor"});
        rectRightAnchor = metadata::ResolveField(rectOwner, {"rightAnchor"});
        if (api::il2cpp_class_get_field_from_name && api::il2cpp_field_get_type && api::il2cpp_class_from_type) {
            if (auto* af = api::il2cpp_class_get_field_from_name(rectOwner, "leftAnchor")) {
                if (auto* apClass = api::il2cpp_class_from_type(api::il2cpp_field_get_type(af))) {
                    anchorTarget = metadata::TypedField(apClass, "target", "UnityEngine.Transform");
                    anchorAbsolute = metadata::TypedField(apClass, "absolute", "System.Int32");
                }
            }
        }
    }
    auto custom = metadata::Layout().customUILabelClass;
    if (custom && api::il2cpp_class_instance_size && api::il2cpp_class_get_field_from_name &&
        api::il2cpp_field_get_flags) {
        constexpr auto name = "isCorrectIllegalCharacters";
        auto field = api::il2cpp_class_get_field_from_name(custom, name);
        auto flag = metadata::TypedField(custom, name, "System.Boolean");
        if (field && !(api::il2cpp_field_get_flags(field) & 0x10) && flag &&
            flag.offset < api::il2cpp_class_instance_size(custom)) correctIllegalCharacters = flag;
    }
    activeEnabled = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Behaviour"),
                                 "get_isActiveAndEnabled", false, "System.Boolean", {});
    auto setter = api::ResolveDeclaredInstance(label, "set_trueTypeFont", "System.Void", {"UnityEngine.Font"});
    if (setter && api::GetMethodPointer(setter) && api::il2cpp_runtime_invoke &&
        api::il2cpp_gchandle_new && api::il2cpp_gchandle_get_target && api::il2cpp_gchandle_free &&
        setter == api::Resolve(label, "set_trueTypeFont", false, "System.Void", {"UnityEngine.Font"})) {
        setFace = setter;
    } else {
        log::Warn("[Font] setter or GC handle metadata unavailable, retaining native faces");
    }
    labelMarkChanged = api::Resolve(label, "MarkAsChanged", false, "System.Void", {});
    widgetMarkChanged = api::Resolve(widget, "MarkAsChanged", false, "System.Void", {});
    rowSetPosition = api::Resolve(api::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Transform"),
                                  "set_localPosition", false, "System.Void", {"UnityEngine.Vector3"});
    if (!labelMarkChanged) log::Warn("[Layout] missing_method=UILabel.MarkAsChanged");
    if (!widgetMarkChanged) log::Warn("[Layout] missing_method=UIWidget.MarkAsChanged");
    if (!rowSetPosition) log::Warn("[Detail] using native Transform.set_localPosition");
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

    // Optional OnFill deferral & dynamic font atlas UV rebuild guards (fail-open if unresolved).
    if (void* onFillAddr = api::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnFill", 3)) {
        hook::Install(onFillAddr, reinterpret_cast<void*>(&Hook_UILabel_OnFill),
                      reinterpret_cast<void**>(&o_UILabel_OnFill), "UILabel.OnFill");
    }
    if (void* updateGeomAddr = api::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "UpdateGeometry", 1)) {
        if (void* onFontChangedAddr = api::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnFontChanged", 1)) {
            hook::Install(updateGeomAddr, reinterpret_cast<void*>(&Hook_UIWidget_UpdateGeometry),
                          reinterpret_cast<void**>(&o_UIWidget_UpdateGeometry), "UIWidget.UpdateGeometry");
            hook::Install(onFontChangedAddr, reinterpret_cast<void*>(&Hook_UILabel_OnFontChanged),
                          reinterpret_cast<void**>(&o_UILabel_OnFontChanged), "UILabel.OnFontChanged");
        }
    }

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

    // Rule 1: Universal Japanese kinsoku bypass on Elements.TextUtil.CorrectIllegalCharactersForUILabel (fail-open).
    if (Il2CppClass* textUtil = api::GetClass("Assembly-CSharp.dll", "Elements", "TextUtil")) {
        const MethodInfo* m = api::Resolve(textUtil, "CorrectIllegalCharactersForUILabel", true,
                                           "System.String", {"Elements.CustomUILabel", "System.String"});
        if (void* addr = api::GetMethodPointer(m); addr && platform::FunctionSpan(addr) >= 16) {
            hook::Install(addr, reinterpret_cast<void*>(&Hook_TextUtil_CorrectIllegalCharacters),
                          reinterpret_cast<void**>(&o_TextUtil_CorrectIllegalCharacters),
                          "TextUtil.CorrectIllegalCharactersForUILabel");
        }
    }

    // Rule 3.1: Universal PartsHeaderBackButton.SetTitleText(string) hook (fail-open).
    if (Il2CppClass* hdrClass = api::GetClass("Assembly-CSharp.dll", "Elements", "PartsHeaderBackButton")) {
        hdrTitleLabel = metadata::TypedField(hdrClass, "titleLabel", "Elements.CustomUILabel");
        hdrTitleLabel2nd = metadata::TypedField(hdrClass, "titleLabel2nd", "Elements.CustomUILabel");
        hdrUnderLine = metadata::TypedField(hdrClass, "underLine", "UISprite");
        hdrLeftOffset = metadata::TypedField(hdrClass, "leftOffset", "System.Int32");
        hdrRightOffset = metadata::TypedField(hdrClass, "rightOffset", "System.Int32");
        const MethodInfo* setTitle = api::Resolve(hdrClass, "SetTitleText", false, "System.Void", {"System.String"});
        if (void* addr = api::GetMethodPointer(setTitle);
            addr && hdrTitleLabel && hdrTitleLabel2nd && hdrUnderLine && labelMarkChanged &&
            widgetMarkChanged && platform::FunctionSpan(addr) >= 16) {
            hook::Install(addr, reinterpret_cast<void*>(&Hook_PartsHeader_SetTitleText),
                          reinterpret_cast<void**>(&o_PartsHeader_SetTitleText),
                          "PartsHeaderBackButton.SetTitleText(string)");
        }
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
