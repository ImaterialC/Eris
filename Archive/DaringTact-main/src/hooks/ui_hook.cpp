#include "ui_hook.h"
#include "graphics_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/translation_mgr.h"
#include "translation/font_mgr.h"
#include "translation/text_setting_mgr.h"
#include "config.h"
#include "logger.h"
#include "plugin/plugin_mgr.h"
#include <chrono>
#ifdef _WIN32
#include "gui/gui.h"
#elif defined(__ANDROID__)
#include "gui/android_gui.h"
#include <unistd.h>
#endif
#include <stdio.h>
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <cctype>

namespace UIHook {
    typedef void (*SetTextFn)(Il2CppObject* this_ptr, Il2CppString* value, void* method);
    typedef void (*TMPSetTextBoolFn)(Il2CppObject* this_ptr, Il2CppString* value, bool syncTextInputBox, void* method);
    static SetTextFn o_UILabel_set_text = nullptr;
    static SetTextFn o_CustomUILabel_set_text = nullptr;
    static SetTextFn o_UIText_set_text = nullptr;
    static SetTextFn o_TMP_Text_set_text = nullptr;
    static SetTextFn o_TMP_Text_SetText1 = nullptr;
    static TMPSetTextBoolFn o_TMP_Text_SetText2 = nullptr;
    static SetTextFn o_TextMesh_set_text = nullptr;

    typedef void (*ProcessText2Fn)(Il2CppObject* this_ptr, bool legacyMode, bool full, void* method);
    static ProcessText2Fn o_UILabel_ProcessText2 = nullptr;

    typedef void (*OnDisableFn)(Il2CppObject* this_ptr, void* method);
    static OnDisableFn o_UILabel_OnDisable = nullptr;

    typedef void (*LateUpdateFn)(Il2CppObject* this_ptr, void* method);
    typedef bool (*UIWidget_UpdateGeometryFn)(Il2CppObject* this_ptr, int32_t frame, void* method);
    typedef void (*UILabel_OnFontChangedFn)(void* font, void* method);

    static LateUpdateFn o_UIPanel_LateUpdate = nullptr;
    static UIWidget_UpdateGeometryFn o_UIWidget_UpdateGeometry = nullptr;
    static UILabel_OnFontChangedFn o_UILabel_OnFontChanged = nullptr;

    typedef Il2CppString* (*ConstTextNameFn)(int32_t textId, void* method);
    static ConstTextNameFn o_ConstText_Name = nullptr;
    static ConstTextNameFn o_ConstText_GetText = nullptr;

    typedef Il2CppString* (*ConstTextFormatFn)(int32_t textId, void* args, void* method);
    static ConstTextFormatFn o_ConstText_Format = nullptr;

    typedef Il2CppObject* (*GetTransformFn)(Il2CppObject* this_ptr, const void* method);
    typedef Il2CppObject* (*GetParentFn)(Il2CppObject* this_ptr, const void* method);
    typedef Il2CppString* (*GetNameFn)(Il2CppObject* this_ptr, const void* method);

    struct Vector3 {
        float x, y, z;
    };

    struct LabelLayoutFields {
        int32_t fontSize;
        int32_t alignment;
        int32_t maxLineCount;
        int32_t overflow;
        int32_t spacingX;
        int32_t spacingY;
        bool overflowEllipsis;
        int32_t width;
        int32_t height;
        void* trueTypeFont;
        void* bitmapFont;
        void* material;
    };

#ifdef _WIN32
    typedef Vector3* (*GetLocalPositionFn)(Vector3* outVal, void* trans, const void* method);
    typedef void (*SetLocalPositionFn)(void* trans, const Vector3* val, const void* method);
    typedef Vector3* (*GetMousePositionFn)(Vector3* outVal, const void* method);
#else
    typedef Vector3 (*GetLocalPositionFn)(void* trans, const void* method);
    typedef void (*SetLocalPositionFn)(void* trans, Vector3 val, const void* method);
    typedef Vector3 (*GetMousePositionFn)(const void* method);
#endif
    typedef int32_t (*StaticInt0Fn)(const void* method);
    typedef bool (*StaticInt1BoolFn)(int32_t arg, const void* method);
    typedef void (*VoidMethodFn)(void* obj, const void* method);
    typedef void* (*PtrMethod0Fn)(void* obj, const void* method);
    typedef void (*SetIntFn)(void* obj, int32_t val, const void* method);
    typedef void (*SetBoolFn)(void* obj, bool val, const void* method);
    typedef void (*SetObjectFn)(void* obj, void* val, const void* method);
    typedef void (*UILabel_OnFillFn)(Il2CppObject* this_ptr, void* verts, void* uvs, void* cols, void* method);

    static GetTransformFn s_Component_get_transform = nullptr;
    static GetParentFn s_Transform_get_parent = nullptr;
    static GetNameFn s_Object_get_name = nullptr;
    static GetLocalPositionFn s_Transform_get_localPosition = nullptr;
    static SetLocalPositionFn s_Transform_set_localPosition = nullptr;
    static StaticInt0Fn s_Input_get_touchCount = nullptr;
    static StaticInt0Fn s_UICamera_CountInputSources = nullptr;
    static StaticInt1BoolFn s_Input_GetMouseButtonDown = nullptr;
    static GetMousePositionFn s_Input_get_mousePosition = nullptr;
    static StaticInt0Fn s_Screen_get_height = nullptr;
    static Il2CppClass* s_customUILabelKlass = nullptr;

    static SetObjectFn s_UILabel_set_trueTypeFont = nullptr;
    static SetObjectFn s_UILabel_set_bitmapFont = nullptr;
    static SetObjectFn s_UILabel_set_material = nullptr;
    static VoidMethodFn s_UILabel_MarkAsChanged = nullptr;

    static SetIntFn s_UIWidget_set_width = nullptr;
    static SetIntFn s_UIWidget_set_height = nullptr;
    static PtrMethod0Fn s_UIWidget_CreatePanel = nullptr;
    static UILabel_OnFillFn o_UILabel_OnFill = nullptr;

    typedef void* (*UIFont_get_dynamicFontFn)(void* this_ptr, const void* method);
    typedef void (*UIFont_set_dynamicFontFn)(void* this_ptr, void* font, const void* method);

    static UIFont_get_dynamicFontFn o_UIFont_get_dynamicFont = nullptr;
    static UIFont_set_dynamicFontFn p_UIFont_set_dynamicFont = nullptr;

    typedef Il2CppObject* (*GetGameObjectFn)(Il2CppObject* comp, const void* method);
    typedef bool (*GetActiveSelfFn)(Il2CppObject* go, const void* method);
    typedef void (*SetActiveNativeFn)(Il2CppObject* go, bool isActive, const void* method);
    typedef void (*SetActiveMonoFn)(Il2CppObject* self, bool isActive, const void* method);
    typedef void (*SetActiveGoFn)(Il2CppObject* self, bool isActive, const void* method);

    static GetGameObjectFn s_Component_get_gameObject = nullptr;
    static GetActiveSelfFn s_GameObject_get_activeSelf = nullptr;
    static GetActiveSelfFn s_GameObject_get_activeInHierarchy = nullptr;
    static SetActiveNativeFn s_GameObject_SetActive = nullptr;
    static SetActiveMonoFn o_ExtensionMethods_SetActiveWithCheck_Mono = nullptr;
    static SetActiveGoFn o_ExtensionMethods_SetActiveWithCheck_Go = nullptr;

    static void (*o_PartsEquipmentDetail_setInfoStatusAndUI)(Il2CppObject* this_ptr, void* method) = nullptr;
    static void (*o_PartsEquipmentDetail_setAlert)(Il2CppObject* this_ptr, bool icon, int32_t textId, void* arg, void* method) = nullptr;
    static void (*o_CustomUILabel_SetText)(Il2CppObject* this_ptr, Il2CppString* str, void* args, void* method) = nullptr;

    static thread_local bool t_inPartsEquipmentSetInfo = false;
    static thread_local bool t_alertCalledInSetInfo = false;
    static thread_local bool t_alertTableWasActive = false;
    static thread_local Il2CppObject* t_currentPartsEquipmentDetail = nullptr;

    static void* s_storyTextLabel = nullptr;
    static void* s_storyNameLabel = nullptr;

    struct TrackedLabelInfo {
        void* cachedPtr = nullptr; // UnityEngine.Object.m_CachedPtr at offset 0x10
        std::string hierarchyPath;
        std::string origJpText;
        std::string lastAppliedText;
        bool origIsRuby = false;
        bool origIsDot = false;
        int32_t constTextId = 0;
        bool hasCustomTextId = false;

        bool hasCapturedLayout = false;
        LabelLayoutFields origLayout{};
        bool hasAppliedLayout = false;
        LabelLayoutFields lastAppliedLayout{};
        bool hasOrigLocalPos = false;
        Vector3 origLocalPos{ 0.0f, 0.0f, 0.0f };
        bool hasAppliedSettings = false;
        bool hasAppliedOffset = false;
    };

    struct StoryLabelState {
        bool initialized = false;
        int32_t origFontSize = 0;
        Vector3 origLocalPos{ 0.0f, 0.0f, 0.0f };
        bool hasOrigLocalPos = false;
    };
    static std::unordered_map<void*, StoryLabelState> s_storyLabelStates;

    struct LastConstTextEval {
        Il2CppString* returnedPtr = nullptr;
        std::string returnedUtf8;
        std::string origJp;
        int32_t textId = 0;
    };

    static thread_local LastConstTextEval t_lastConstText;
    static thread_local bool t_inLabelRefresh = false;
    static thread_local int t_inOnFillDepth = 0;
    static thread_local int t_inPanelLateUpdateDepth = 0;
    static thread_local uint64_t t_onFontChangedGen = 0;

    static std::mutex s_pendingOnFillMutex;
    static std::vector<Il2CppObject*> s_pendingOnFillReapply;
    static std::unordered_set<Il2CppObject*> s_pendingOnFillSet;

    static std::unordered_set<void*> s_storyLabels;
    static std::unordered_set<void*> s_subtitleLabels;
    static std::unordered_map<void*, Il2CppString*> s_lastSubtitleLabelStr;
    static std::unordered_map<void*, std::string> s_lastFallbackSubtitleText;
    static std::mutex s_labelsMutex;

    static std::mutex s_trackedMutex;
    static std::unordered_map<Il2CppObject*, TrackedLabelInfo> s_trackedLabels;
    static std::unordered_set<Il2CppObject*> s_activeLabels;
    static std::atomic<bool> s_pendingLabelRefresh{false};

    // Cross-platform safe memory helpers (SafeReadPtr works via SEH on Windows and process_vm_readv on Linux/Android)
    static void* TryGetUnityCachedPtr(Il2CppObject* obj) {
        if (!obj) return nullptr;
        void* ptr = nullptr;
        if (SafeReadPtr((const void*)((uintptr_t)obj + 0x10), &ptr)) {
            return ptr;
        }
        return nullptr;
    }

    static bool SafeIsUnityObjectAlive(void* obj) {
        if (!obj) return false;
        void* ptr = nullptr;
        if (SafeReadPtr((const void*)((uintptr_t)obj + 0x10), &ptr)) {
            return ptr != nullptr;
        }
        return false;
    }

    static Il2CppClass* TryGetObjectKlass(Il2CppObject* obj) {
        if (!obj) return nullptr;
        void* klass = nullptr;
        if (SafeReadPtr((const void*)obj, &klass)) {
            return (Il2CppClass*)klass;
        }
        return nullptr;
    }

    static Il2CppObject* TryCallGetTransform(GetTransformFn fn, Il2CppObject* comp) {
        if (!fn || !comp) return nullptr;
        __try {
            return fn(comp, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppObject* TryCallGetParent(GetParentFn fn, Il2CppObject* trans) {
        if (!fn || !trans) return nullptr;
        __try {
            return fn(trans, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppString* TryCallGetName(GetNameFn fn, Il2CppObject* obj) {
        if (!fn || !obj) return nullptr;
        __try {
            return fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppObject* SafeGetGameObject(Il2CppObject* comp) {
        if (!comp || !s_Component_get_gameObject) return nullptr;
        __try {
            return s_Component_get_gameObject(comp, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeGetActiveSelf(Il2CppObject* go) {
        if (!go || !s_GameObject_get_activeSelf) return false;
        __try {
            return s_GameObject_get_activeSelf(go, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeGetActiveInHierarchy(Il2CppObject* go) {
        if (!go || !s_GameObject_get_activeInHierarchy) return false;
        __try {
            return s_GameObject_get_activeInHierarchy(go, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void SafeSetGameObjectActive(Il2CppObject* go, bool active) {
        if (!go || !s_GameObject_SetActive) return;
        __try {
            s_GameObject_SetActive(go, active, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    using GetCurTextIdFn = int32_t (*)(Il2CppObject*, const void*);
    using GetStrTextIdFn = Il2CppString* (*)(Il2CppObject*, const void*);

    static bool SafeReadCustomLabelGetters(GetCurTextIdFn fnCur, GetStrTextIdFn fnStr, Il2CppObject* obj,
                                           int32_t* outId, Il2CppString** outStr) {
        __try {
            if (fnCur) *outId = fnCur(obj, nullptr);
            if (fnStr) *outStr = fnStr(obj, nullptr);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool TryReadCustomUILabelTextIdInfo(Il2CppObject* obj, int32_t* outCurTextId) {
        if (!obj) return false;
        constexpr int32_t kTextId_NONE = 1672466659;       // Elements.eTextId.NONE
        constexpr int32_t kTextId_NONE_LABEL = 1717165195; // Elements.eTextId.NONE_LABEL

        static GetCurTextIdFn s_getCurTextId = nullptr;
        static GetStrTextIdFn s_getStrTextId = nullptr;
        static std::once_flag s_customLblGettersOnce;
        std::call_once(s_customLblGettersOnce, []() {
            s_getCurTextId = (GetCurTextIdFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "CustomUILabel", "get_CurTextId", 0);
            s_getStrTextId = (GetStrTextIdFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "CustomUILabel", "get_StrTextId", 0);
        });

        int32_t curTextId = 0;
        Il2CppString* strTextId = nullptr;
        if (!SafeReadCustomLabelGetters(s_getCurTextId, s_getStrTextId, obj, &curTextId, &strTextId)) {
            return false;
        }

        if (curTextId == kTextId_NONE || curTextId == kTextId_NONE_LABEL) {
            curTextId = 0;
        }
        if (outCurTextId) *outCurTextId = curTextId;
        if (curTextId != 0) return true;
        if (strTextId) {
            std::string s = Il2CppUtils::Il2CppStringToUtf8(strTextId);
            if (!s.empty() && s != "NONE" && s != "NONE_LABEL") {
                return true;
            }
        }
        return false;
    }

    static bool TryReadLabelFields(Il2CppObject* obj, Il2CppString** outText, bool* outIsRuby, bool* outIsDot) {
        if (!obj) return false;
        Il2CppString* text = nullptr;
        bool ruby = false;
        bool dot = false;
        if (!SafeReadMemory((const void*)((uintptr_t)obj + 0x1A0), &text)) return false;
        if (!SafeReadBool((const void*)((uintptr_t)obj + 0x221), &ruby)) return false;
        if (!SafeReadBool((const void*)((uintptr_t)obj + 0x22C), &dot)) return false;
        if (outText) *outText = text;
        if (outIsRuby) *outIsRuby = ruby;
        if (outIsDot) *outIsDot = dot;
        return true;
    }

    static void TryWriteLabelFields(Il2CppObject* obj, Il2CppString* newText, bool isRuby, bool isDot) {
        if (!obj) return;
        if (newText) {
            SafeWritePtr((void*)((uintptr_t)obj + 0x1A0), newText);
        }
        SafeWriteBool((void*)((uintptr_t)obj + 0x221), isRuby);
        SafeWriteBool((void*)((uintptr_t)obj + 0x22C), isDot);
    }

#ifdef _WIN32
    static bool SafeGetLocalPosition(GetLocalPositionFn fn, void* trans, Vector3* outVal) {
        __try {
            if (!fn || !trans || !outVal) return false;
            fn(outVal, trans, nullptr);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeSetLocalPosition(SetLocalPositionFn fn, void* trans, const Vector3* val) {
        __try {
            if (!fn || !trans || !val) return false;
            fn(trans, val, nullptr);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
#else
    static bool SafeGetLocalPosition(GetLocalPositionFn fn, void* trans, Vector3* outVal) {
        if (!fn || !trans || !outVal) return false;
        if (!SafeIsUnityObjectAlive(trans)) return false;
        *outVal = fn(trans, nullptr);
        return true;
    }

    static bool SafeSetLocalPosition(SetLocalPositionFn fn, void* trans, const Vector3* val) {
        if (!fn || !trans || !val) return false;
        if (!SafeIsUnityObjectAlive(trans)) return false;
        fn(trans, *val, nullptr);
        return true;
    }
#endif

    [[maybe_unused]] static void SafeCallVoid(VoidMethodFn fn, void* obj) {
        __try {
            if (fn && obj) fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    [[maybe_unused]] static void SafeCallSetInt(SetIntFn fn, void* obj, int32_t val) {
        __try {
            if (fn && obj) fn(obj, val, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    [[maybe_unused]] static void SafeCallSetBool(SetBoolFn fn, void* obj, bool val) {
        __try {
            if (fn && obj) fn(obj, val, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    [[maybe_unused]] static void SafeCallSetObject(SetObjectFn fn, void* obj, void* val) {
        __try {
            if (fn && obj) fn(obj, val, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallUIFontSetDynamicFont(UIFont_set_dynamicFontFn fn, void* obj, void* font) {
        __try {
            if (fn && obj) fn(obj, font, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static int32_t SafeReadUIFontSize(void* uiFont) {
        if (!uiFont) return 0;
        int32_t sz = 0;
        return SafeReadInt32((const void*)((uintptr_t)uiFont + 0x60), &sz) ? sz : 0;
    }

    static bool SafeUpdatePtrField(void* obj, uintptr_t offset, void* desired, bool& dirty) {
        void* cur = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur != desired) {
            if (!SafeWritePtr((void*)((uintptr_t)obj + offset), desired)) return false;
            dirty = true;
        }
        return true;
    }

    static bool SafeUpdateInt32Field(void* obj, uintptr_t offset, int32_t desired, bool& dirty) {
        int32_t cur = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur != desired) {
            if (!SafeWriteInt32((void*)((uintptr_t)obj + offset), desired)) return false;
            dirty = true;
        }
        return true;
    }

    struct ScopedLabelRefreshGuard {
        bool prev;
        ScopedLabelRefreshGuard() : prev(t_inLabelRefresh) { t_inLabelRefresh = true; }
        ~ScopedLabelRefreshGuard() { t_inLabelRefresh = prev; }
    };

    struct ScopedOnFillGuard {
        ScopedOnFillGuard() { ++t_inOnFillDepth; }
        ~ScopedOnFillGuard() { --t_inOnFillDepth; }
    };

    struct ScopedPanelLateUpdateGuard {
        ScopedPanelLateUpdateGuard() { ++t_inPanelLateUpdateDepth; }
        ~ScopedPanelLateUpdateGuard() { --t_inPanelLateUpdateDepth; }
    };

    static bool ShouldDeferPanelMutation() {
        return t_inOnFillDepth > 0 || t_inPanelLateUpdateDepth > 0;
    }

    static void QueuePendingLabelReapply(void* lbl) {
        if (!lbl || !SafeIsUnityObjectAlive(lbl)) return;
        Il2CppObject* obj = static_cast<Il2CppObject*>(lbl);
        std::lock_guard<std::mutex> lock(s_pendingOnFillMutex);
        if (s_pendingOnFillSet.insert(obj).second) {
            s_pendingOnFillReapply.push_back(obj);
        }
    }

    static void* TryCallPtr0(PtrMethod0Fn fn, void* obj) {
        if (!fn || !obj) return nullptr;
        __try {
            return fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void EnsureLabelHasPanel(void* lbl) {
        if (!lbl || !s_UIWidget_CreatePanel || !SafeIsUnityObjectAlive(lbl)) return;
        void* panel = nullptr;
        if (SafeReadPtr((const void*)((uintptr_t)lbl + 0xE8), &panel) && !panel) {
            ScopedLabelRefreshGuard guard;
            TryCallPtr0(s_UIWidget_CreatePanel, lbl);
        }
    }

    static void CallLabelMarkAsChanged(void* lbl) {
        if (!lbl || !SafeIsUnityObjectAlive(lbl)) return;
        if (ShouldDeferPanelMutation()) {
            QueuePendingLabelReapply(lbl);
            return;
        }
        if (s_UILabel_MarkAsChanged) {
            ScopedLabelRefreshGuard guard;
            SafeCallVoid(s_UILabel_MarkAsChanged, lbl);
        } else {
            SafeWriteBool((void*)((uintptr_t)lbl + 0x25C), true);
        }
        EnsureLabelHasPanel(lbl);
    }

    static bool SetLabelIntProp(void* obj, uintptr_t offset, SetIntFn setter, int32_t desired, bool& dirty) {
        int32_t cur = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (setter && SafeIsUnityObjectAlive(obj)) {
            ScopedLabelRefreshGuard guard;
            SafeCallSetInt(setter, obj, desired);
            dirty = true;
            return true;
        }
        return SafeUpdateInt32Field(obj, offset, desired, dirty);
    }

    static bool SetLabelObjProp(void* obj, uintptr_t offset, SetObjectFn setter, void* desired, bool& dirty) {
        void* cur = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (setter && SafeIsUnityObjectAlive(obj)) {
            ScopedLabelRefreshGuard guard;
            SafeCallSetObject(setter, obj, desired);
            dirty = true;
            return true;
        }
        return SafeUpdatePtrField(obj, offset, desired, dirty);
    }

    // Defer panel/layout field writes while inside UILabel.OnFill or UIPanel.LateUpdate, and update scalar
    // UILabel fields directly so setters like set_fontSize (ProcessAndRequest) and set_maxLineCount
    // (MakePixelPerfect when overflow == ShrinkContent) do not mutate geometry/ProcessText prematurely.
    static bool ApplyOrDeferIntField(void* obj, uintptr_t offset, int32_t desired, bool& dirty, bool& deferred) {
        int32_t cur = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (ShouldDeferPanelMutation()) {
            deferred = true;
            return true;
        }
        if (!SafeWriteInt32((void*)((uintptr_t)obj + offset), desired)) return false;
        dirty = true;
        return true;
    }

    static bool ApplyOrDeferBoolField(void* obj, uintptr_t offset, bool desired, bool& dirty, bool& deferred) {
        bool cur = false;
        if (!SafeReadBool((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (ShouldDeferPanelMutation()) {
            deferred = true;
            return true;
        }
        if (!SafeWriteBool((void*)((uintptr_t)obj + offset), desired)) return false;
        dirty = true;
        return true;
    }

    static bool ApplyOrDeferPtrField(void* obj, uintptr_t offset, void* desired, bool& dirty, bool& deferred) {
        void* cur = nullptr;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (ShouldDeferPanelMutation()) {
            deferred = true;
            return true;
        }
        if (!SafeWritePtr((void*)((uintptr_t)obj + offset), desired)) return false;
        dirty = true;
        return true;
    }

    static bool ApplyOrDeferWidgetDim(void* obj, uintptr_t offset, SetIntFn setter, int32_t desired, bool& dirty, bool& deferred) {
        int32_t cur = 0;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + offset), &cur)) return false;
        if (cur == desired) return true;
        if (ShouldDeferPanelMutation()) {
            deferred = true;
            return true;
        }
        return SetLabelIntProp(obj, offset, setter, desired, dirty);
    }

    // Apply NGUI bitmapFont/trueTypeFont without letting set_bitmapFont(null) clear mTrueTypeFont after it is set,
    // and never call RemoveFromPanel()-triggering setters inside OnFill / UIPanel.UpdateWidgets.
    static void ApplyLabelFontPair(void* lbl, void* ttfFont, void* bitmapFont, void* material, bool clearMaterialIfNoTTF, bool& dirty, bool* outDeferred = nullptr) {
        if (!lbl || !SafeIsUnityObjectAlive(lbl)) return;
        void* targetBitmap = bitmapFont;
        void* targetTTF = bitmapFont ? nullptr : ttfFont;

        void* curTTF = nullptr;
        void* curBitmap = nullptr;
        void* curMat = nullptr;
        SafeReadPtr((const void*)((uintptr_t)lbl + 0x190), &curTTF);
        SafeReadPtr((const void*)((uintptr_t)lbl + 0x198), &curBitmap);
        SafeReadPtr((const void*)((uintptr_t)lbl + 0x1E0), &curMat);

        bool fontDiffers = (curBitmap != targetBitmap) || (curTTF != targetTTF);
        bool shouldSetMat = (material != nullptr) || clearMaterialIfNoTTF;
        bool matDiffers = shouldSetMat && (curMat != material);

        if (!fontDiffers && !matDiffers) {
            return;
        }
        if (ShouldDeferPanelMutation()) {
            QueuePendingLabelReapply(lbl);
            if (outDeferred) *outDeferred = true;
            return;
        }

        if (targetBitmap) {
            if (curTTF) {
                // Clear mTrueTypeFont via setter first so SetActiveFont(null) updates mActiveTTF & mFontUsage.
                SetLabelObjProp(lbl, 0x190, s_UILabel_set_trueTypeFont, nullptr, dirty);
                if (!s_UILabel_set_trueTypeFont) {
                    SafeWritePtr((void*)((uintptr_t)lbl + 0x250), nullptr);
                }
            }
            SetLabelObjProp(lbl, 0x198, s_UILabel_set_bitmapFont, targetBitmap, dirty);
        } else if (targetTTF) {
            // Apply target mMaterial before set_trueTypeFont so its internal ProcessText sees the updated material.
            if (shouldSetMat && curMat != material) {
                SetLabelObjProp(lbl, 0x1E0, s_UILabel_set_material, material, dirty);
            }
            if (curBitmap && !s_UILabel_set_trueTypeFont) {
                SetLabelObjProp(lbl, 0x198, s_UILabel_set_bitmapFont, nullptr, dirty);
            }
            if (SetLabelObjProp(lbl, 0x190, s_UILabel_set_trueTypeFont, targetTTF, dirty) && !s_UILabel_set_trueTypeFont) {
                SafeWritePtr((void*)((uintptr_t)lbl + 0x250), targetTTF);
            }
        } else {
            if (curTTF) {
                SetLabelObjProp(lbl, 0x190, s_UILabel_set_trueTypeFont, nullptr, dirty);
            }
            if (curBitmap) {
                SetLabelObjProp(lbl, 0x198, s_UILabel_set_bitmapFont, nullptr, dirty);
            }
        }

        if (shouldSetMat) {
            SetLabelObjProp(lbl, 0x1E0, s_UILabel_set_material, material, dirty);
        }
        EnsureLabelHasPanel(lbl);
    }

    static bool TryReadLabelLayout(Il2CppObject* obj, LabelLayoutFields* outLayout) {
        if (!obj || !outLayout) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x1A8), &outLayout->fontSize)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x1B0), &outLayout->alignment)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x1B8), &outLayout->maxLineCount)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x1DC), &outLayout->overflow)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x20C), &outLayout->spacingX)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0x210), &outLayout->spacingY)) return false;
        if (!SafeReadBool((const void*)((uintptr_t)obj + 0x220), &outLayout->overflowEllipsis)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0xAC), &outLayout->width)) return false;
        if (!SafeReadInt32((const void*)((uintptr_t)obj + 0xB0), &outLayout->height)) return false;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + 0x190), &outLayout->trueTypeFont)) return false;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + 0x198), &outLayout->bitmapFont)) return false;
        if (!SafeReadPtr((const void*)((uintptr_t)obj + 0x1E0), &outLayout->material)) return false;

        if (outLayout->fontSize <= 0 && outLayout->bitmapFont) {
            int32_t dynSize = SafeReadUIFontSize(outLayout->bitmapFont);
            if (dynSize > 0) {
                outLayout->fontSize = dynSize;
            }
        }
        if (outLayout->fontSize <= 0) {
            outLayout->fontSize = 24;
        }
        return true;
    }

    static bool TryWriteLabelLayout(Il2CppObject* obj, const LabelLayoutFields* inLayout, bool* outDeferred = nullptr) {
        if (!obj || !inLayout) return false;
        bool dirty = false;
        bool deferred = false;
        ApplyLabelFontPair(obj, inLayout->trueTypeFont, inLayout->bitmapFont, inLayout->material, true, dirty, &deferred);
        if (deferred) {
            if (outDeferred) *outDeferred = true;
            return false;
        }
        if (!ApplyOrDeferIntField(obj, 0x1A8, inLayout->fontSize, dirty, deferred)) return false;
        if (!ApplyOrDeferIntField(obj, 0x1B0, inLayout->alignment, dirty, deferred)) return false;
        if (!ApplyOrDeferIntField(obj, 0x1B8, inLayout->maxLineCount, dirty, deferred)) return false;
        if (!ApplyOrDeferIntField(obj, 0x1DC, inLayout->overflow, dirty, deferred)) return false;
        if (!ApplyOrDeferIntField(obj, 0x20C, inLayout->spacingX, dirty, deferred)) return false;
        if (!ApplyOrDeferIntField(obj, 0x210, inLayout->spacingY, dirty, deferred)) return false;
        if (!ApplyOrDeferBoolField(obj, 0x220, inLayout->overflowEllipsis, dirty, deferred)) return false;
        if (!ApplyOrDeferWidgetDim(obj, 0xAC, s_UIWidget_set_width, inLayout->width, dirty, deferred)) return false;
        if (!ApplyOrDeferWidgetDim(obj, 0xB0, s_UIWidget_set_height, inLayout->height, dirty, deferred)) return false;
        if (deferred) {
            QueuePendingLabelReapply(obj);
            if (outDeferred) *outDeferred = true;
            return false;
        }
        if (dirty) {
            CallLabelMarkAsChanged(obj);
        }
        return true;
    }

    static std::string NormalizeHierarchyNodeName(std::string name) {
        if (name.empty()) return name;

        const std::string cloneSpace = " (Clone)";
        size_t pos = 0;
        while ((pos = name.find(cloneSpace, pos)) != std::string::npos) {
            name.erase(pos, cloneSpace.size());
        }

        const std::string cloneNoSpace = "(Clone)";
        pos = 0;
        while ((pos = name.find(cloneNoSpace, pos)) != std::string::npos) {
            name.erase(pos, cloneNoSpace.size());
        }

        if (!name.empty()) {
            bool allDigits = true;
            for (char c : name) {
                if (!std::isdigit((unsigned char)c)) {
                    allDigits = false;
                    break;
                }
            }
            if (allDigits) {
                return "*";
            }
        }
        return name;
    }

    static std::string ComputeHierarchyPath(Il2CppObject* component) {
        if (!component || !s_Component_get_transform || !s_Transform_get_parent || !s_Object_get_name) {
            return "";
        }

        void* cachedPtr = TryGetUnityCachedPtr(component);
        if (!cachedPtr) return "";

        Il2CppObject* trans = TryCallGetTransform(s_Component_get_transform, component);
        if (!trans) return "";

        std::vector<std::string> segments;
        segments.reserve(16);

        int depth = 0;
        while (trans && depth < 32) {
            if (!TryGetUnityCachedPtr(trans)) break;
            Il2CppString* nameStr = TryCallGetName(s_Object_get_name, trans);
            if (nameStr) {
                std::string seg = NormalizeHierarchyNodeName(Il2CppUtils::Il2CppStringToUtf8(nameStr));
                if (!seg.empty()) {
                    segments.push_back(std::move(seg));
                }
            }
            trans = TryCallGetParent(s_Transform_get_parent, trans);
            depth++;
        }

        if (segments.empty()) return "";

        std::string fullPath;
        for (auto it = segments.rbegin(); it != segments.rend(); ++it) {
            if (!fullPath.empty()) fullPath.push_back('/');
            fullPath += *it;
        }
        return fullPath;
    }

    void SetStoryLabels(void* textLabel, void* nameLabel) {
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_storyTextLabel = textLabel;
        s_storyNameLabel = nameLabel;
        if (textLabel) s_storyLabels.insert(textLabel);
        if (nameLabel) s_storyLabels.insert(nameLabel);
    }

    void AddStoryLabel(void* label) {
        if (!label) return;
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_storyLabels.insert(label);
    }

    void ClearStoryLabels() {
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_storyTextLabel = nullptr;
        s_storyNameLabel = nullptr;
        s_storyLabels.clear();
        s_storyLabelStates.clear();
    }

    void SetSubtitleLabels(void* subLabel, void* overrideLabel, void* useLabel) {
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        if (subLabel) s_subtitleLabels.insert(subLabel);
        if (overrideLabel) s_subtitleLabels.insert(overrideLabel);
        if (useLabel) s_subtitleLabels.insert(useLabel);
    }

    void ClearSubtitleLabels() {
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_subtitleLabels.clear();
        s_lastSubtitleLabelStr.clear();
        s_lastFallbackSubtitleText.clear();
    }

    struct MovieSubtitleTracker {
        std::atomic<bool> active{false};
        std::atomic<int> movieId{0};
        std::atomic<uint32_t> playerHandle{0};
        std::atomic<void*> label{nullptr};
        std::atomic<void*> movieMgr{nullptr};
        std::atomic<void*> subMgr{nullptr};
        std::chrono::steady_clock::time_point startTime{};
        std::atomic<int> lastCueIdx{-2};
        std::atomic<float> lastLogTime{-999.0f};
        std::atomic<bool> loggedCriSync{false};
    };
    static MovieSubtitleTracker s_movieTracker;

    static bool IsSubtitleLabelPtr(void* ptr) {
        if (!ptr) return false;
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        return s_subtitleLabels.find(ptr) != s_subtitleLabels.end();
    }

    static bool IsStoryHierarchyPath(const std::string& hierarchyPath) {
        if (hierarchyPath.empty()) return false;
        if (hierarchyPath.find("ViewStory") == std::string::npos) return false;
        return hierarchyPath.find("TextFrame/TextLabel") != std::string::npos ||
               hierarchyPath.find("TextFrame/DoubleLabel") != std::string::npos ||
               hierarchyPath.find("NameFrame/NameLabel") != std::string::npos;
    }

    void RequestRefreshLabels() {
        s_pendingLabelRefresh.store(true);
    }

    enum class StoryLabelKind {
        None = 0,
        Dialogue,
        SpeakerName,
        OtherStory
    };

    static StoryLabelKind GetStoryLabelKind(void* ptr) {
        if (!ptr) return StoryLabelKind::None;
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        if (s_storyLabels.find(ptr) == s_storyLabels.end()) return StoryLabelKind::None;
        if (ptr == s_storyTextLabel) return StoryLabelKind::Dialogue;
        if (ptr == s_storyNameLabel) return StoryLabelKind::SpeakerName;
        return StoryLabelKind::OtherStory;
    }

    static bool IsStoryLabel(void* ptr) {
        return GetStoryLabelKind(ptr) != StoryLabelKind::None;
    }

    static std::mutex s_uiFontMutex;
    static std::unordered_map<void*, void*> s_origUIFontDynamic;
    static std::unordered_set<void*> s_knownUIFonts;

    static void* Hook_UIFont_get_dynamicFont(void* this_ptr, const void* method) {
        if (!this_ptr) return nullptr;

        if (Config::Current.enable_custom_font && FontManager::CurrentFontSupportsJapanese()) {
            void* customFont = FontManager::GetDefaultFont();
            if (customFont) {
                std::lock_guard<std::mutex> lock(s_uiFontMutex);
                s_knownUIFonts.insert(this_ptr);

                void* curDyn = nullptr;
                if (SafeReadPtr((const void*)((uintptr_t)this_ptr + 0x58), &curDyn) && curDyn != customFont) {
                    if (s_origUIFontDynamic.find(this_ptr) == s_origUIFontDynamic.end()) {
                        s_origUIFontDynamic[this_ptr] = curDyn;
                    }
                    if (p_UIFont_set_dynamicFont) {
                        SafeCallUIFontSetDynamicFont(p_UIFont_set_dynamicFont, this_ptr, customFont);
                    } else {
                        SafeWritePtr((void*)((uintptr_t)this_ptr + 0x58), customFont);
                    }
                }
                return customFont;
            }
        }
        return o_UIFont_get_dynamicFont ? o_UIFont_get_dynamicFont(this_ptr, method) : nullptr;
    }

    void SyncUIFonts() {
        std::lock_guard<std::mutex> lock(s_uiFontMutex);
        void* targetFont = (Config::Current.enable_custom_font && FontManager::CurrentFontSupportsJapanese()) ? FontManager::GetDefaultFont() : nullptr;

        for (void* uiFont : s_knownUIFonts) {
            if (!uiFont || !SafeIsUnityObjectAlive(uiFont)) continue;

            void* fontToApply = targetFont;
            if (!fontToApply) {
                auto it = s_origUIFontDynamic.find(uiFont);
                if (it != s_origUIFontDynamic.end()) {
                    fontToApply = it->second;
                }
            }

            if (fontToApply) {
                if (p_UIFont_set_dynamicFont) {
                    SafeCallUIFontSetDynamicFont(p_UIFont_set_dynamicFont, uiFont, fontToApply);
                } else {
                    SafeWritePtr((void*)((uintptr_t)uiFont + 0x58), fontToApply);
                }
            }
        }
        RequestRefreshLabels();
    }

    static Il2CppObject* SafeCallStaticSingletonInstance(Il2CppClass* klass) {
        if (!klass || !Il2Cpp::il2cpp_class_get_method_from_name || !Il2Cpp::il2cpp_method_get_pointer) return nullptr;
        __try {
            for (Il2CppClass* c = klass; c != nullptr;
                 c = Il2Cpp::il2cpp_class_get_parent ? Il2Cpp::il2cpp_class_get_parent(c) : nullptr) {
                const MethodInfo* mi = Il2Cpp::il2cpp_class_get_method_from_name(c, "get_Instance", 0);
                if (!mi) mi = Il2Cpp::il2cpp_class_get_method_from_name(c, "get_instance", 0);
                if (mi) {
                    void* addr = Il2Cpp::il2cpp_method_get_pointer(mi);
                    if (!addr) continue;
                    typedef void* (*StaticGetterFn)(const void*);
                    void* inst = ((StaticGetterFn)addr)(mi);
                    if (inst) return (Il2CppObject*)inst;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return nullptr;
    }

    static Il2CppClass* SafeGetObjClass(Il2CppObject* obj) {
        if (!obj || !Il2Cpp::il2cpp_object_get_class) return nullptr;
        __try {
            return Il2Cpp::il2cpp_object_get_class(obj);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static Il2CppString* SafeCallToStringObj(Il2CppObject* val, Il2CppClass* valKlass) {
        if (!val || !valKlass || !Il2Cpp::il2cpp_class_get_method_from_name || !Il2Cpp::il2cpp_method_get_pointer) return nullptr;
        __try {
            const MethodInfo* mi = Il2Cpp::il2cpp_class_get_method_from_name(valKlass, "ToString", 0);
            if (mi) {
                void* addr = Il2Cpp::il2cpp_method_get_pointer(mi);
                if (addr) {
                    typedef Il2CppString* (*ToStrFn)(void*, const void*);
                    return ((ToStrFn)addr)(val, mi);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return nullptr;
    }

    static std::string ExtractIl2CppStringOrObscured(Il2CppObject* val) {
        if (!val) return "";
        void* kp = nullptr;
        if (!SafeReadPtr(val, &kp) || !kp) return "";

        Il2CppClass* valKlass = SafeGetObjClass(val);
        if (!valKlass) return "";

        Il2CppClass* strKlass = Il2CppUtils::GetClass("mscorlib.dll", "System", "String");
        if (valKlass == strKlass) {
            return Il2CppUtils::Il2CppStringToUtf8((Il2CppString*)val);
        }
        Il2CppString* s = SafeCallToStringObj(val, valKlass);
        if (s) return Il2CppUtils::Il2CppStringToUtf8(s);
        return "";
    }

    using GetUserObjPropFn = Il2CppObject* (*)(Il2CppObject*, const void*);

    static Il2CppObject* SafeCallUserNameChain(GetUserObjPropFn fnInfo, GetUserObjPropFn fnName, Il2CppObject* ud) {
        if (!ud || !fnInfo || !fnName) return nullptr;
        __try {
            Il2CppObject* userInfo = fnInfo(ud, nullptr);
            return userInfo ? fnName(userInfo, nullptr) : nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static void EnsurePlayerNameResolved(const std::string& hierarchyPath = "", const std::string& labelText = "") {
        if (!Translation::GetPlayerName().empty()) return;

        // Fast backup: observe player name label directly if present in UI hierarchy
        if (!hierarchyPath.empty() && !labelText.empty() && labelText.size() <= 24 &&
            labelText.find('\n') == std::string::npos && labelText.find(':') == std::string::npos &&
            labelText.find('/') == std::string::npos && !Il2CppUtils::ContainsJapanese(labelText)) {
            if (hierarchyPath.find("UserName") != std::string::npos ||
                hierarchyPath.find("PlayerName") != std::string::npos) {
                bool digitsOnly = std::all_of(labelText.begin(), labelText.end(), [](unsigned char c) {
                    return (c >= '0' && c <= '9') || c == ',' || c == '.';
                });
                if (!digitsOnly) {
                    Translation::SetPlayerName(labelText);
                    Logger::Log("[UI] Captured player name from UI label hierarchy.");
                    return;
                }
            }
        }

        static std::mutex s_resolveMutex;
        static std::chrono::steady_clock::time_point s_lastTry;
        {
            std::lock_guard<std::mutex> lock(s_resolveMutex);
            auto now = std::chrono::steady_clock::now();
            if (s_lastTry.time_since_epoch().count() != 0 &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastTry).count() < 2000) {
                return;
            }
            s_lastTry = now;
        }

        // Resolve via Elements.UserData (Singleton<UserData>.get_Instance() -> get_UserInfo() -> get_UserName())
        static GetUserObjPropFn s_getUserInfo = nullptr;
        static GetUserObjPropFn s_getUserName = nullptr;
        static Il2CppClass* s_udKlass = nullptr;
        static std::once_flag s_userOnce;
        std::call_once(s_userOnce, []() {
            s_udKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "UserData");
            if (s_udKlass) {
                s_getUserInfo = (GetUserObjPropFn)Il2CppUtils::GetMethodAddr(s_udKlass, "get_UserInfo", 0);
            }
            Il2CppClass* uiKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "UserInfo");
            if (uiKlass) {
                s_getUserName = (GetUserObjPropFn)Il2CppUtils::GetMethodAddr(uiKlass, "get_UserName", 0);
            }
        });

        Il2CppObject* ud = s_udKlass ? SafeCallStaticSingletonInstance(s_udKlass) : nullptr;
        Il2CppObject* nameObj = SafeCallUserNameChain(s_getUserInfo, s_getUserName, ud);
        if (nameObj) {
            std::string nameStr = ExtractIl2CppStringOrObscured(nameObj);
            if (!nameStr.empty() && nameStr.size() <= 32) {
                Translation::SetPlayerName(nameStr);
                Logger::Log("[UI] Resolved player name from Elements.UserData.");
            }
        }
    }

    static bool IsEmptyOrWhitespace(const std::string& str) {
        if (str.empty()) return true;
        for (size_t i = 0; i < str.length(); ++i) {
            unsigned char c = (unsigned char)str[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
            // Check for UTF-8 full-width space \u3000: 0xE3 0x80 0x80
            if (c == 0xE3 && i + 2 < str.length() &&
                (unsigned char)str[i + 1] == 0x80 && (unsigned char)str[i + 2] == 0x80) {
                i += 2;
                continue;
            }
            return false;
        }
        return true;
    }

    static std::string NormalizeFullwidthPunctInMixedText(std::string text) {
        if (text.empty()) return text;
        // Replace full-width space \u3000 (\xE3\x80\x80) with ASCII space " "
        const std::string fwSpace = "\xE3\x80\x80";
        size_t pos = 0;
        while ((pos = text.find(fwSpace, pos)) != std::string::npos) {
            text.replace(pos, fwSpace.length(), " ");
            pos += 1;
        }
        // Replace full-width percent \uFF05 (\xEF\xBC\x85) with ASCII percent "%"
        const std::string fwPercent = "\xEF\xBC\x85";
        pos = 0;
        while ((pos = text.find(fwPercent, pos)) != std::string::npos) {
            text.replace(pos, fwPercent.length(), "%");
            pos += 1;
        }
        return text;
    }

    static void ApplyStoryLabelSettings(Il2CppObject* lbl, const std::string& settingTag) {
        if (!lbl) return;

        TextSettingManager::TextSetting setting;
        if (!Config::Current.enable_text_settings || !TextSettingManager::GetSetting(settingTag, setting)) {
            return;
        }

        std::lock_guard<std::mutex> lock(s_labelsMutex);
        StoryLabelState& state = s_storyLabelStates[lbl];
        if (!state.initialized) {
            int32_t origSz = 24;
            if (SafeReadInt32((const void*)((uintptr_t)lbl + 0x1A8), &origSz) && origSz > 0) {
                state.origFontSize = origSz;
            } else {
                state.origFontSize = 24;
            }
            Il2CppObject* trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
            if (trans && s_Transform_get_localPosition) {
                state.hasOrigLocalPos = SafeGetLocalPosition(s_Transform_get_localPosition, trans, &state.origLocalPos);
            }
            state.initialized = true;
        }

        int32_t baseSize = state.origFontSize;
        int32_t newSize = baseSize;
        if (setting.hasFontSize) {
            newSize = setting.fontSize;
        } else if (setting.hasFontSizeScale) {
            newSize = (int32_t)(baseSize * setting.fontSizeScale);
        }
        if (setting.hasFontSizeDelta) {
            newSize += setting.fontSizeDelta;
        }
        if (newSize < 8) newSize = 8;
        bool storyDirty = false;
        bool storyDeferred = false;
        ApplyOrDeferIntField(lbl, 0x1A8, newSize, storyDirty, storyDeferred);

        if (setting.hasSpacingY) {
            ApplyOrDeferIntField(lbl, 0x210, setting.spacingY, storyDirty, storyDeferred);
        }

        if (state.hasOrigLocalPos && (setting.hasOffsetX || setting.hasOffsetY)) {
            Il2CppObject* trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
            if (trans && s_Transform_set_localPosition) {
                Vector3 newPos = state.origLocalPos;
                if (setting.hasOffsetX) newPos.x += setting.offsetX;
                if (setting.hasOffsetY) newPos.y += setting.offsetY;
                if (ShouldDeferPanelMutation()) {
                    storyDeferred = true;
                } else {
                    SafeSetLocalPosition(s_Transform_set_localPosition, trans, &newPos);
                }
            }
        }

        if (Config::Current.enable_custom_font) {
            void* customFont = nullptr;
            if (!setting.font.empty()) {
                customFont = FontManager::GetFont(setting.font);
            } else {
                customFont = FontManager::GetDefaultFont();
            }
            if (customFont) {
                void* fontMat = FontManager::GetFontMaterial(customFont);
                ApplyLabelFontPair(lbl, customFont, nullptr, fontMat, false, storyDirty, &storyDeferred);
                if (!storyDeferred && s_customUILabelKlass && TryGetObjectKlass(lbl) == s_customUILabelKlass) {
                    ApplyOrDeferPtrField(lbl, 0x2C0, customFont, storyDirty, storyDeferred);
                }
            }
        }
        if (storyDeferred) {
            QueuePendingLabelReapply(lbl);
            return;
        }
        if (storyDirty) {
            CallLabelMarkAsChanged(lbl);
        }
    }

    static void ApplyTextSettingsToLabel(Il2CppObject* lbl, TrackedLabelInfo& info, bool isTranslated, const std::string& targetText = "") {
        if (!lbl) return;

        // Capture initial layout once
        if (!info.hasCapturedLayout) {
            if (TryReadLabelLayout(lbl, &info.origLayout)) {
                info.hasCapturedLayout = true;
            }
        }

        if (!info.hasCapturedLayout) return;

        Il2CppObject* trans = nullptr;

        if (!isTranslated) {
            if (!info.hasAppliedSettings) {
                return; // Label has never been modified; leave untranslated labels completely untouched!
            }
            bool deferredRestore = false;
            LabelLayoutFields curLayout{};
            if (info.hasAppliedLayout && TryReadLabelLayout(lbl, &curLayout)) {
                // Only restore fields that are still at the value our mod applied; if the game itself
                // reconfigured a field on a reused/shared label (e.g., PartsHeader), preserve the game's
                // new value and adopt it as origLayout.
                bool dirtyRestore = false;
                auto restoreInt = [&](size_t off, int32_t& origVal, int32_t curVal, int32_t appliedVal) {
                    if (curVal == appliedVal) {
                        ApplyOrDeferIntField(lbl, off, origVal, dirtyRestore, deferredRestore);
                    } else {
                        origVal = curVal;
                    }
                };
                auto restoreDim = [&](size_t off, SetIntFn setter, int32_t& origVal, int32_t curVal, int32_t appliedVal) {
                    if (curVal == appliedVal) {
                        ApplyOrDeferWidgetDim(lbl, off, setter, origVal, dirtyRestore, deferredRestore);
                    } else {
                        origVal = curVal;
                    }
                };
                restoreInt(0x1A8, info.origLayout.fontSize,     curLayout.fontSize,     info.lastAppliedLayout.fontSize);
                restoreInt(0x1B0, info.origLayout.alignment,    curLayout.alignment,    info.lastAppliedLayout.alignment);
                restoreInt(0x1B8, info.origLayout.maxLineCount, curLayout.maxLineCount, info.lastAppliedLayout.maxLineCount);
                restoreInt(0x1DC, info.origLayout.overflow,     curLayout.overflow,     info.lastAppliedLayout.overflow);
                restoreInt(0x20C, info.origLayout.spacingX,     curLayout.spacingX,     info.lastAppliedLayout.spacingX);
                restoreInt(0x210, info.origLayout.spacingY,     curLayout.spacingY,     info.lastAppliedLayout.spacingY);
                restoreDim(0xAC,  s_UIWidget_set_width,         info.origLayout.width,        curLayout.width,        info.lastAppliedLayout.width);
                restoreDim(0xB0,  s_UIWidget_set_height,        info.origLayout.height,       curLayout.height,       info.lastAppliedLayout.height);
                if (curLayout.overflowEllipsis == info.lastAppliedLayout.overflowEllipsis) {
                    ApplyOrDeferBoolField(lbl, 0x220, info.origLayout.overflowEllipsis, dirtyRestore, deferredRestore);
                } else {
                    info.origLayout.overflowEllipsis = curLayout.overflowEllipsis;
                }
                bool canRestoreTTF = (curLayout.trueTypeFont == info.lastAppliedLayout.trueTypeFont);
                bool canRestoreBitmap = (curLayout.bitmapFont == info.lastAppliedLayout.bitmapFont);
                bool canRestoreMat = (curLayout.material == info.lastAppliedLayout.material);
                if (!canRestoreTTF) info.origLayout.trueTypeFont = curLayout.trueTypeFont;
                if (!canRestoreBitmap) info.origLayout.bitmapFont = curLayout.bitmapFont;
                if (!canRestoreMat) info.origLayout.material = curLayout.material;

                void* targetTTF = canRestoreTTF ? info.origLayout.trueTypeFont : curLayout.trueTypeFont;
                void* targetBitmap = canRestoreBitmap ? info.origLayout.bitmapFont : curLayout.bitmapFont;
                void* targetMat = canRestoreMat ? info.origLayout.material : curLayout.material;
                ApplyLabelFontPair(lbl, targetTTF, targetBitmap, targetMat, true, dirtyRestore, &deferredRestore);
                if (!deferredRestore) {
                    if (s_customUILabelKlass && TryGetObjectKlass(lbl) == s_customUILabelKlass) {
                        void* origFontObj = targetBitmap ? targetBitmap : targetTTF;
                        if (origFontObj) {
                            ApplyOrDeferPtrField(lbl, 0x2C0, origFontObj, dirtyRestore, deferredRestore);
                        }
                    }
                    if (!deferredRestore && dirtyRestore) {
                        CallLabelMarkAsChanged(lbl);
                    }
                }
            } else {
                TryWriteLabelLayout(lbl, &info.origLayout, &deferredRestore);
            }
            if (!deferredRestore && info.hasAppliedOffset && info.hasOrigLocalPos) {
                if (ShouldDeferPanelMutation()) {
                    deferredRestore = true;
                } else {
                    trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                    if (trans && s_Transform_set_localPosition) {
                        SafeSetLocalPosition(s_Transform_set_localPosition, trans, &info.origLocalPos);
                    }
                    info.hasAppliedOffset = false;
                }
            }
            if (deferredRestore) {
                QueuePendingLabelReapply(lbl);
                return;
            }
            info.hasAppliedSettings = false;
            info.hasAppliedLayout = false;
            return;
        }

        // Text settings resolution
        TextSettingManager::TextSetting setting;
        bool hasSetting = false;
        if (Config::Current.enable_text_settings) {
            hasSetting = TextSettingManager::GetSetting(info.hierarchyPath, setting);
        }

        bool dirty = false;
        bool deferred = false;

        // Custom font application for translated text
        const std::string& effectiveText = !targetText.empty() ? targetText : info.lastAppliedText;
        bool hasNonBlankText = !effectiveText.empty() && !IsEmptyOrWhitespace(effectiveText);
        bool hasJpGlyphs = hasNonBlankText && Il2CppUtils::ContainsJapanese(effectiveText);
        if (Config::Current.enable_custom_font && hasNonBlankText && !hasJpGlyphs) {
            void* customFont = nullptr;
            if (hasSetting && !setting.font.empty()) {
                customFont = FontManager::GetFont(setting.font);
            } else {
                customFont = FontManager::GetDefaultFont();
            }

            if (customFont) {
                void* fontMat = FontManager::GetFontMaterial(customFont);

                // In NGUI, a TrueTypeFont dynamic label must have mFont == null
                // so NGUI renders with mTrueTypeFont and does not tamper with the shared UIFont!
                ApplyLabelFontPair(lbl, customFont, nullptr, fontMat, true, dirty, &deferred);
                if (!deferred && s_customUILabelKlass && TryGetObjectKlass(lbl) == s_customUILabelKlass) {
                    ApplyOrDeferPtrField(lbl, 0x2C0, customFont, dirty, deferred);
                }
            }
        } else if (hasJpGlyphs && (info.origLayout.bitmapFont || info.origLayout.trueTypeFont)) {
            ApplyLabelFontPair(lbl, info.origLayout.trueTypeFont, info.origLayout.bitmapFont, info.origLayout.material, true, dirty, &deferred);
            if (!deferred && s_customUILabelKlass && TryGetObjectKlass(lbl) == s_customUILabelKlass) {
                void* origFontObj = info.origLayout.bitmapFont ? info.origLayout.bitmapFont : info.origLayout.trueTypeFont;
                if (origFontObj) {
                    ApplyOrDeferPtrField(lbl, 0x2C0, origFontObj, dirty, deferred);
                }
            }
        }
        if (deferred) {
            QueuePendingLabelReapply(lbl);
            return;
        }

        int32_t targetFontSize = info.origLayout.fontSize;
        int32_t targetOverflow = info.origLayout.overflow;
        int32_t targetMaxLines = info.origLayout.maxLineCount;

        if (hasSetting) {
            if (setting.hasFontSize) {
                targetFontSize = setting.fontSize;
            } else if (setting.hasFontSizeScale) {
                targetFontSize = (int32_t)(info.origLayout.fontSize * setting.fontSizeScale);
            }
            if (setting.hasFontSizeDelta) {
                targetFontSize += setting.fontSizeDelta;
            }
            if (setting.hasOverflow) {
                if (setting.overflow == 0 /*ShrinkContent*/ &&
                    (info.origLayout.overflow == 2 /*ResizeFreely*/ || info.origLayout.overflow == 3 /*ResizeHeight*/)) {
                    // Do NOT switch ResizeFreely or ResizeHeight to ShrinkContent unless explicitly overridden with width
                    if (setting.hasWidth || setting.hasWidthScale) {
                        targetOverflow = 0;
                    }
                } else {
                    targetOverflow = setting.overflow;
                }
            }
            if (setting.hasMaxLines) {
                targetMaxLines = setting.maxLines;
            }
            if (setting.hasAlignment) {
                ApplyOrDeferIntField(lbl, 0x1B0, setting.alignment, dirty, deferred);
            }
            if (setting.hasWidth) {
                ApplyOrDeferWidgetDim(lbl, 0xAC, s_UIWidget_set_width, setting.width, dirty, deferred);
            } else if (setting.hasWidthScale) {
                int32_t scaledW = (int32_t)(info.origLayout.width * setting.widthScale);
                ApplyOrDeferWidgetDim(lbl, 0xAC, s_UIWidget_set_width, scaledW, dirty, deferred);
            }
            if (setting.hasHeight) {
                ApplyOrDeferWidgetDim(lbl, 0xB0, s_UIWidget_set_height, setting.height, dirty, deferred);
            } else if (setting.hasHeightScale) {
                int32_t scaledH = (int32_t)(info.origLayout.height * setting.heightScale);
                ApplyOrDeferWidgetDim(lbl, 0xB0, s_UIWidget_set_height, scaledH, dirty, deferred);
            }
            if (setting.hasSpacingX) {
                ApplyOrDeferIntField(lbl, 0x20C, setting.spacingX, dirty, deferred);
            }
            if (setting.hasSpacingY) {
                ApplyOrDeferIntField(lbl, 0x210, setting.spacingY, dirty, deferred);
            }
            if (setting.hasEllipsis) {
                ApplyOrDeferBoolField(lbl, 0x220, setting.ellipsis, dirty, deferred);
            }

            // ONLY touch localPosition if an explicit offset was configured in text_settings.json!
            if (setting.hasOffsetX || setting.hasOffsetY) {
                trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                if (trans && s_Transform_get_localPosition && s_Transform_set_localPosition) {
                    if (!info.hasOrigLocalPos) {
                        if (SafeGetLocalPosition(s_Transform_get_localPosition, trans, &info.origLocalPos)) {
                            info.hasOrigLocalPos = true;
                        }
                    }
                    if (info.hasOrigLocalPos) {
                        Vector3 newPos = info.origLocalPos;
                        if (setting.hasOffsetX) newPos.x += setting.offsetX;
                        if (setting.hasOffsetY) newPos.y += setting.offsetY;
                        Vector3 curPos{ 0.0f, 0.0f, 0.0f };
                        auto posDiff = [](float a, float b) { return (a - b) > 0.001f || (b - a) > 0.001f; };
                        bool needPosWrite = !SafeGetLocalPosition(s_Transform_get_localPosition, trans, &curPos) ||
                                            posDiff(curPos.x, newPos.x) || posDiff(curPos.y, newPos.y) || posDiff(curPos.z, newPos.z);
                        if (needPosWrite) {
                            if (ShouldDeferPanelMutation()) {
                                deferred = true;
                            } else {
                                SafeSetLocalPosition(s_Transform_set_localPosition, trans, &newPos);
                                info.hasAppliedOffset = true;
                            }
                        }
                    }
                }
            } else if (info.hasAppliedOffset && info.hasOrigLocalPos) {
                // Settings no longer request an offset; restore original position
                if (ShouldDeferPanelMutation()) {
                    deferred = true;
                } else {
                    trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                    if (trans && s_Transform_set_localPosition) {
                        SafeSetLocalPosition(s_Transform_set_localPosition, trans, &info.origLocalPos);
                    }
                    info.hasAppliedOffset = false;
                }
            }
        } else if (info.hasAppliedOffset && info.hasOrigLocalPos) {
            if (ShouldDeferPanelMutation()) {
                deferred = true;
            } else {
                trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                if (trans && s_Transform_set_localPosition) {
                    SafeSetLocalPosition(s_Transform_set_localPosition, trans, &info.origLocalPos);
                }
                info.hasAppliedOffset = false;
            }
        }

        if (Config::Current.global_font_scale_pct != 100 && Config::Current.global_font_scale_pct > 0) {
            targetFontSize = (targetFontSize * Config::Current.global_font_scale_pct) / 100;
        }
        // Clamp targetFontSize so rules never shrink a label below (std::max)(14, (fontSize * 70) / 100)
        int32_t minFontSize = (std::max)(14, (info.origLayout.fontSize * 70) / 100);
        if (targetFontSize < minFontSize) {
            targetFontSize = minFontSize;
        }

        EnsurePlayerNameResolved(info.hierarchyPath, info.origJpText);

        if (Config::Current.auto_shrink_single_line &&
            (!hasSetting || (!setting.hasOverflow && !setting.hasMaxLines))) {
            bool isBlank = (info.lastAppliedText.empty() || IsEmptyOrWhitespace(info.lastAppliedText));
            bool singleLineText = !isBlank &&
                                  info.origJpText.find('\n') == std::string::npos &&
                                  info.lastAppliedText.find('\n') == std::string::npos;
            bool singleLineBox = (info.origLayout.width >= 36) &&
                                 (info.origLayout.height >= info.origLayout.fontSize &&
                                  info.origLayout.height <= info.origLayout.fontSize * 2 + 12);
            bool isBoundedWidget = false;
            if (!info.hierarchyPath.empty()) {
                const auto& hp = info.hierarchyPath;
                static const char* const kBoundedHints[] = {
                    "Button", "btn", "Btn", "DialogTitle", "TitleObject", "Header",
                    "Tab", "tab", "Toggle", "Plate", "Category", "Filter", "Slot",
                    "Equip", "Badge", "Footer", "Banner", "State_Active", "State_Normal",
                    "ActiveNode", "InactiveNode", "Menu", "Rank", "Card", "Title"
                };
                for (const char* hint : kBoundedHints) {
                    if (hp.find(hint) != std::string::npos) {
                        isBoundedWidget = true;
                        break;
                    }
                }
            }
            bool isBoundedSingleLineHeight = isBoundedWidget &&
                                             (info.origLayout.height >= info.origLayout.fontSize &&
                                              info.origLayout.height <= info.origLayout.fontSize * 3 + 16);
            bool isBoundedFreely = (info.origLayout.overflow == 2 /*ResizeFreely*/ && isBoundedWidget && info.origLayout.width >= 36);
            if (singleLineText && (singleLineBox || isBoundedSingleLineHeight) &&
                (info.origLayout.overflow == 1 /*ClampContent*/ || info.origLayout.maxLineCount == 1 || isBoundedFreely) &&
                info.origLayout.overflow != 3 /*ResizeHeight*/) {
                targetOverflow = 0; // ShrinkContent
                targetMaxLines = 1;
                if (!hasSetting || (!setting.hasHeight && !setting.hasHeightScale)) {
                    ApplyOrDeferWidgetDim(lbl, 0xB0, s_UIWidget_set_height, info.origLayout.height, dirty, deferred);
                }
            } else if (!isBlank && info.origLayout.overflow == 1 /*ClampContent*/ && info.origLayout.width >= 60) {
                targetOverflow = 0; // ShrinkContent prevents hard clipping on multi-line ClampContent boxes
                targetMaxLines = (singleLineText && (singleLineBox || isBoundedSingleLineHeight)) ? 1 : 0;
            } else if (!isBlank && isTranslated && info.origLayout.overflow == 2 /*ResizeFreely*/ &&
                       !singleLineBox && !isBoundedSingleLineHeight && info.origLayout.width >= 200 &&
                       info.origLayout.height >= info.origLayout.fontSize * 2 &&
                       (info.lastAppliedText.find('\n') != std::string::npos || info.lastAppliedText.size() > 52)) {
                targetOverflow = 0; // ShrinkContent constrains wide multi-line / Bond ResizeFreely boxes to mWidth x mHeight
                targetMaxLines = 0;
            }
        }

        // Relax mMaxLineCount from 1 to 0 when translated string has \n so NGUI WrapText does not shrink font to 1px
        if (info.lastAppliedText.find('\n') != std::string::npos) {
            if (targetMaxLines == 1) {
                targetMaxLines = 0;
            }
        }

        ApplyOrDeferIntField(lbl, 0x1A8, targetFontSize, dirty, deferred);
        ApplyOrDeferIntField(lbl, 0x1DC, targetOverflow, dirty, deferred);
        ApplyOrDeferIntField(lbl, 0x1B8, targetMaxLines, dirty, deferred);

        if (deferred) {
            QueuePendingLabelReapply(lbl);
            return;
        }
        if (dirty) {
            CallLabelMarkAsChanged(lbl);
        }

        info.hasAppliedSettings = true;
        info.hasAppliedLayout = TryReadLabelLayout(lbl, &info.lastAppliedLayout);
    }

    static bool MatchesRecentConstTextTemplate(const std::string& text) {
        if (t_lastConstText.origJp.empty() || text.empty()) return false;
        size_t placeholderPos = t_lastConstText.origJp.find("{0");
        if (placeholderPos == std::string::npos) return false;
        if (placeholderPos >= 2) {
            std::string prefix = t_lastConstText.origJp.substr(0, placeholderPos);
            if (text.rfind(prefix, 0) == 0) {
                return true;
            }
        }
        size_t closeBrace = t_lastConstText.origJp.rfind('}');
        if (closeBrace != std::string::npos && closeBrace + 2 < t_lastConstText.origJp.size()) {
            std::string suffix = t_lastConstText.origJp.substr(closeBrace + 1);
            if (text.size() >= suffix.size() &&
                text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0) {
                return true;
            }
        }
        return false;
    }

    static void PruneDeadTrackedLabelsLocked() {
        for (auto it = s_trackedLabels.begin(); it != s_trackedLabels.end(); ) {
            void* livePtr = TryGetUnityCachedPtr(it->first);
            if (!livePtr || livePtr != it->second.cachedPtr) {
                s_activeLabels.erase(it->first);
                it = s_trackedLabels.erase(it);
            } else {
                ++it;
            }
        }
        if (s_trackedLabels.size() >= 3072) {
            size_t toErase = s_trackedLabels.size() - 2048;
            for (auto it = s_trackedLabels.begin(); it != s_trackedLabels.end() && toErase > 0; --toErase) {
                s_activeLabels.erase(it->first);
                it = s_trackedLabels.erase(it);
            }
        }
    }

    static std::mutex s_movieCueMutex;
    static int s_lastSubtitleMovieId = 0;
    static std::string s_lastSubtitleOrigJp;
    static size_t s_currentSubtitleCueIndex = 0;

    static bool TryTranslateMovieSubtitleLabel(const std::string& hierarchyPath, const std::string& origJp, std::string& outTranslated) {
        if (!Config::Current.enable_story_translation && !Config::Current.enable_ui_translation) return false;
        if (origJp.empty()) return false;

        if (!hierarchyPath.empty() && Translation::TranslateUIPath(hierarchyPath, origJp, outTranslated)) {
            return true;
        }

        std::lock_guard<std::mutex> lock(s_movieCueMutex);
        int curMovieId = Translation::GetActiveMovieId();
        if (curMovieId != s_lastSubtitleMovieId) {
            s_lastSubtitleMovieId = curMovieId;
            s_lastSubtitleOrigJp.clear();
            s_currentSubtitleCueIndex = 0;
        }

        size_t cueIdx = s_currentSubtitleCueIndex;
        if (!s_lastSubtitleOrigJp.empty() && origJp != s_lastSubtitleOrigJp) {
            cueIdx = s_currentSubtitleCueIndex + 1;
        }

        bool matched = Translation::TranslateMovieSubtitle(curMovieId, (int)cueIdx, -1.0f, origJp, outTranslated);
        if (s_lastSubtitleOrigJp.empty() || origJp != s_lastSubtitleOrigJp) {
            s_lastSubtitleOrigJp = origJp;
            s_currentSubtitleCueIndex = cueIdx;
        }
        if (!matched) {
            if (Translation::TranslateUIPath("*", origJp, outTranslated) || Translation::TranslateText(origJp, outTranslated)) {
                matched = true;
            }
        }
        return matched;
    }

    // Evaluates and returns the replacement Il2CppString* (or nullptr if unchanged) for a UILabel/CustomUILabel
    static Il2CppString* EvaluateLabelText(Il2CppObject* this_ptr, Il2CppString* inValue, bool isFromSetText) {
        if (!this_ptr || !inValue) return nullptr;
        if (IsStoryLabel(this_ptr)) return nullptr;

        void* cachedPtr = TryGetUnityCachedPtr(this_ptr);
        if (!cachedPtr) return nullptr;

        std::string currentStr = Il2CppUtils::Il2CppStringToUtf8(inValue);
        if (currentStr.empty()) return nullptr;

        bool hasJp = Il2CppUtils::ContainsJapanese(currentStr);
        bool hasLatin = false;
        for (char c : currentStr) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                hasLatin = true;
                break;
            }
        }
        bool matchedLastConstText = (isFromSetText && inValue == t_lastConstText.returnedPtr && !t_lastConstText.origJp.empty());

        std::string hierarchyPath;
        std::string origJp;
        int32_t constTextId = 0;
        bool hasCustomTextId = false;
        bool origIsRuby = false;
        bool origIsDot = false;
        LabelLayoutFields origLayout{};
        bool hasOrigLayout = false;

        {
            std::lock_guard<std::mutex> lock(s_trackedMutex);
            s_activeLabels.insert(this_ptr);
            auto it = s_trackedLabels.find(this_ptr);
            if (it != s_trackedLabels.end() && it->second.cachedPtr != cachedPtr) {
                s_trackedLabels.erase(it);
                it = s_trackedLabels.end();
            }

            if (it == s_trackedLabels.end()) {
                if (!hasJp && !matchedLastConstText && !hasLatin) {
                    return nullptr;
                }
                if (s_trackedLabels.size() >= 4096) {
                    PruneDeadTrackedLabelsLocked();
                    s_activeLabels.insert(this_ptr);
                }
                TrackedLabelInfo info;
                info.cachedPtr = cachedPtr;
                TryReadLabelFields(this_ptr, nullptr, &info.origIsRuby, &info.origIsDot);
                if (s_customUILabelKlass && TryGetObjectKlass(this_ptr) == s_customUILabelKlass) {
                    info.hasCustomTextId = TryReadCustomUILabelTextIdInfo(this_ptr, &info.constTextId);
                }
                it = s_trackedLabels.emplace(this_ptr, std::move(info)).first;
            } else {
                if (s_customUILabelKlass && TryGetObjectKlass(this_ptr) == s_customUILabelKlass) {
                    int32_t cid = 0;
                    if (TryReadCustomUILabelTextIdInfo(this_ptr, &cid)) {
                        it->second.hasCustomTextId = true;
                        if (cid != 0) it->second.constTextId = cid;
                    }
                }
            }

            TrackedLabelInfo& info = it->second;
            if (matchedLastConstText) {
                info.origJpText = t_lastConstText.origJp;
                info.constTextId = t_lastConstText.textId;
                info.hasCustomTextId = true;
            } else if (hasJp) {
                if (currentStr != info.lastAppliedText) {
                    info.origJpText = currentStr;
                    TryReadLabelFields(this_ptr, nullptr, &info.origIsRuby, &info.origIsDot);
                }
            } else if (hasLatin) {
                // Non-Japanese string with Latin letters (translated via MasterDB, UI Path, ConstText, or native English)
                if (Config::Current.enable_text_settings || Config::Current.enable_custom_font) {
                    info.lastAppliedText = currentStr;
                    if (info.hierarchyPath.empty()) {
                        info.hierarchyPath = ComputeHierarchyPath(this_ptr);
                    }
                    ApplyTextSettingsToLabel(this_ptr, info, true);
                    return nullptr;
                }
                if (isFromSetText && currentStr != info.lastAppliedText) {
                    info.origJpText.clear();
                    info.lastAppliedText.clear();
                    return nullptr;
                }
                if (info.origJpText.empty()) {
                    return nullptr;
                }
            } else {
                return nullptr;
            }

            if (info.hierarchyPath.empty()) {
                info.hierarchyPath = ComputeHierarchyPath(this_ptr);
            }

            if (info.hasCapturedLayout) {
                origLayout = info.origLayout;
                hasOrigLayout = true;
            }

            hierarchyPath = info.hierarchyPath;
            origJp = info.origJpText;
            constTextId = info.constTextId;
            hasCustomTextId = info.hasCustomTextId;
            origIsRuby = info.origIsRuby;
            origIsDot = info.origIsDot;
        }

        if (origJp.empty()) return nullptr;

        std::string targetText;
        bool shouldTranslate = false;
        bool isSubtitleLabel = IsSubtitleLabelPtr(this_ptr) ||
                               (!hierarchyPath.empty() &&
                                hierarchyPath.find("SubtitleArea/Subtitle/") != std::string::npos);
        bool isStoryUiPath = IsStoryHierarchyPath(hierarchyPath);

        if (Config::Current.enable_ui_translation) {
            if (!hierarchyPath.empty() && Translation::TranslateUIPath(hierarchyPath, origJp, targetText)) {
                shouldTranslate = true;
            } else if (constTextId != 0 && Translation::TranslateConstText(constTextId, targetText)) {
                shouldTranslate = true;
            } else if (Translation::TranslateText(origJp, targetText)) {
                shouldTranslate = true;
            } else if (isSubtitleLabel && TryTranslateMovieSubtitleLabel(hierarchyPath, origJp, targetText)) {
                shouldTranslate = true;
            }
        } else if (Config::Current.enable_story_translation && (Translation::GetActiveStoryId() != 0 || Translation::GetActiveMovieId() != 0)) {
            if (Translation::TranslateText(origJp, targetText)) {
                shouldTranslate = true;
            } else if (isSubtitleLabel && TryTranslateMovieSubtitleLabel(hierarchyPath, origJp, targetText)) {
                shouldTranslate = true;
            }
        }

        if (!shouldTranslate && Il2CppUtils::ContainsJapanese(origJp)) {
            Translation::RecordTextDebug(isStoryUiPath ? "Story" : "UI",
                                         "Untranslated",
                                         hierarchyPath,
                                         origJp,
                                         "",
                                         "",
                                         0,
                                         false);
        }

        if (!shouldTranslate && Config::Current.dump_missing_strings) {
            if (!hierarchyPath.empty() &&
                !isSubtitleLabel &&
                !isStoryUiPath &&
                Translation::GetActiveStoryId() == 0 &&
                !hasCustomTextId &&
                constTextId == 0 &&
                !Translation::IsKnownDynamicString(origJp) &&
                !MatchesRecentConstTextTemplate(origJp)) {
                Translation::DumpUIPath(hierarchyPath, origJp);
            }
        }

        if (shouldTranslate && !targetText.empty()) {
            if (IsEmptyOrWhitespace(targetText)) {
                shouldTranslate = false;
                targetText.clear();
            } else {
                targetText = NormalizeFullwidthPunctInMixedText(targetText);
                // Single-line box newline collapse: if origJp has no \n and translated has \n,
                // collapse newlines ONLY if physical container height cannot fit multiple lines (h > 0 && h < fs * 2).
                // Do NOT collapse when container height is sufficient (h >= fs * 2 or h == 0),
                // so multi-line English button labels (e.g. "Data\nLink") can relax mMaxLineCount from 1 to 0 in ApplyTextSettingsToLabel.
                if (origJp.find('\n') == std::string::npos && targetText.find('\n') != std::string::npos) {
                    int32_t h = 0, fs = 24;
                    if (hasOrigLayout) {
                        h = origLayout.height;
                        fs = origLayout.fontSize > 0 ? origLayout.fontSize : 24;
                    } else {
                        LabelLayoutFields tempLayout{};
                        if (TryReadLabelLayout(this_ptr, &tempLayout)) {
                            h = tempLayout.height;
                            fs = tempLayout.fontSize > 0 ? tempLayout.fontSize : 24;
                        }
                    }
                    if (h > 0 && h < fs * 2) {
                        for (char& c : targetText) {
                            if (c == '\n' || c == '\r') {
                                c = ' ';
                            }
                        }
                    }
                }
            }
        }

        if (shouldTranslate && !targetText.empty()) {
            {
                std::lock_guard<std::mutex> lock(s_trackedMutex);
                auto it = s_trackedLabels.find(this_ptr);
                if (it != s_trackedLabels.end()) {
                    it->second.lastAppliedText = targetText;
                    ApplyTextSettingsToLabel(this_ptr, it->second, true, targetText);
                }
            }
            if (targetText != currentStr) {
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(targetText);
                if (trStr) {
                    TryWriteLabelFields(this_ptr, nullptr, false, false);
                    return trStr;
                }
            }
            return nullptr;
        } else {
            // If translation was disabled or removed, restore original Japanese if label currently holds lastAppliedText
            bool needRestore = false;
            {
                std::lock_guard<std::mutex> lock(s_trackedMutex);
                auto it = s_trackedLabels.find(this_ptr);
                if (it != s_trackedLabels.end()) {
                    ApplyTextSettingsToLabel(this_ptr, it->second, false);
                    if (!it->second.lastAppliedText.empty()) {
                        if (currentStr == it->second.lastAppliedText && currentStr != origJp) {
                            needRestore = true;
                        }
                        it->second.lastAppliedText.clear();
                    }
                }
            }
            if (needRestore) {
                Il2CppString* jpStr = Il2CppUtils::Utf8ToIl2CppString(origJp);
                if (jpStr) {
                    TryWriteLabelFields(this_ptr, nullptr, origIsRuby, origIsDot);
                    return jpStr;
                }
            }
            return nullptr;
        }
    }

    static void RefreshActiveLabelsOnMainThread() {
        if (!o_UILabel_set_text) return;

        std::vector<std::pair<Il2CppObject*, TrackedLabelInfo>> snapshot;
        {
            std::lock_guard<std::mutex> lock(s_trackedMutex);
            snapshot.reserve(s_activeLabels.size());
            for (auto it = s_activeLabels.begin(); it != s_activeLabels.end(); ) {
                Il2CppObject* lbl = *it;
                void* liveCachedPtr = TryGetUnityCachedPtr(lbl);
                if (!liveCachedPtr) {
                    s_trackedLabels.erase(lbl);
                    it = s_activeLabels.erase(it);
                    continue;
                }
                auto infoIt = s_trackedLabels.find(lbl);
                if (infoIt == s_trackedLabels.end() || infoIt->second.cachedPtr != liveCachedPtr) {
                    if (infoIt != s_trackedLabels.end()) s_trackedLabels.erase(infoIt);
                    it = s_activeLabels.erase(it);
                    continue;
                }
                if (!infoIt->second.origJpText.empty() || !infoIt->second.lastAppliedText.empty()) {
                    snapshot.emplace_back(lbl, infoIt->second);
                }
                ++it;
            }
        }

        t_inLabelRefresh = true;
        for (const auto& pair : snapshot) {
            Il2CppObject* lbl = pair.first;
            const TrackedLabelInfo& info = pair.second;
            if (TryGetUnityCachedPtr(lbl) != info.cachedPtr) continue;

            Il2CppString* curStrObj = nullptr;
            if (!TryReadLabelFields(lbl, &curStrObj, nullptr, nullptr) || !curStrObj) continue;
            std::string curUtf8 = Il2CppUtils::Il2CppStringToUtf8(curStrObj);

            std::string desiredText;
            bool isTranslated = false;

            if (!info.origJpText.empty()) {
                desiredText = info.origJpText;
                if (Config::Current.enable_ui_translation) {
                    std::string tr;
                    if (!info.hierarchyPath.empty() && Translation::TranslateUIPath(info.hierarchyPath, info.origJpText, tr)) {
                        desiredText = tr;
                        isTranslated = true;
                    } else if (info.constTextId != 0 && Translation::TranslateConstText(info.constTextId, tr)) {
                        desiredText = tr;
                        isTranslated = true;
                    } else if (Translation::TranslateText(info.origJpText, tr)) {
                        desiredText = tr;
                        isTranslated = true;
                    }
                }
            } else if (!info.lastAppliedText.empty()) {
                desiredText = info.lastAppliedText;
                isTranslated = true;
            }

            {
                std::lock_guard<std::mutex> lock(s_trackedMutex);
                auto it = s_trackedLabels.find(lbl);
                if (it != s_trackedLabels.end()) {
                    it->second.lastAppliedText = isTranslated ? desiredText : "";
                    ApplyTextSettingsToLabel(lbl, it->second, isTranslated);
                }
            }

            if (desiredText != curUtf8) {
                Il2CppString* newStr = Il2CppUtils::Utf8ToIl2CppString(desiredText);
                if (newStr) {
                    TryWriteLabelFields(lbl, nullptr, isTranslated ? false : info.origIsRuby, isTranslated ? false : info.origIsDot);
                    o_UILabel_set_text(lbl, newStr, nullptr);
                }
            } else if (o_UILabel_ProcessText2) {
                o_UILabel_ProcessText2(lbl, false, true, nullptr);
            }
        }
        t_inLabelRefresh = false;
    }

    std::vector<InspectorLabelEntry> GetRecentInspectorLabels() {
        std::vector<InspectorLabelEntry> result;
        std::lock_guard<std::mutex> lock(s_trackedMutex);
        result.reserve(s_activeLabels.size());
        for (Il2CppObject* lbl : s_activeLabels) {
            if (!lbl) continue;
            void* livePtr = TryGetUnityCachedPtr(lbl);
            if (!livePtr) continue;
            auto it = s_trackedLabels.find(lbl);
            if (it == s_trackedLabels.end() || it->second.cachedPtr != livePtr) continue;
            const TrackedLabelInfo& info = it->second;
            if (info.hierarchyPath.empty()) continue;
            if (info.origJpText.empty() && info.lastAppliedText.empty()) continue;

            InspectorLabelEntry entry;
            entry.hierarchyPath = info.hierarchyPath;
            entry.origJpText = info.origJpText;
            entry.currentText = !info.lastAppliedText.empty() ? info.lastAppliedText : info.origJpText;
            entry.origFontSize = info.hasCapturedLayout ? info.origLayout.fontSize : 24;
            entry.origOverflow = info.hasCapturedLayout ? info.origLayout.overflow : 0;
            entry.origMaxLines = info.hasCapturedLayout ? info.origLayout.maxLineCount : 0;
            entry.width = info.hasCapturedLayout ? info.origLayout.width : 0;
            entry.height = info.hasCapturedLayout ? info.origLayout.height : 0;

            int32_t curSz = entry.origFontSize;
            int32_t curOv = entry.origOverflow;
            int32_t curMl = entry.origMaxLines;
            SafeReadInt32((const void*)((uintptr_t)lbl + 0x1A8), &curSz);
            SafeReadInt32((const void*)((uintptr_t)lbl + 0x1DC), &curOv);
            SafeReadInt32((const void*)((uintptr_t)lbl + 0x1B8), &curMl);
            entry.curFontSize = curSz;
            entry.curOverflow = curOv;
            entry.curMaxLines = curMl;

            TextSettingManager::TextSetting setting;
            if (TextSettingManager::GetSetting(info.hierarchyPath, setting)) {
                if (setting.hasOffsetX) entry.offsetX = setting.offsetX;
                if (setting.hasOffsetY) entry.offsetY = setting.offsetY;
            }
            result.push_back(std::move(entry));
        }

        std::sort(result.begin(), result.end(), [](const InspectorLabelEntry& a, const InspectorLabelEntry& b) {
            return a.hierarchyPath < b.hierarchyPath;
        });
        return result;
    }

    static void ToggleInGameMenu() {
#ifdef _WIN32
        GUI::ToggleMenu();
#elif defined(__ANDROID__)
        AndroidGUI::ToggleMenu();
#endif
    }

    static int32_t SafeGetActiveTouchCount() {
        int32_t count = 0;
        if (s_Input_get_touchCount) {
            count = s_Input_get_touchCount(nullptr);
        } else if (s_UICamera_CountInputSources) {
            count = s_UICamera_CountInputSources(nullptr);
        }
        if (count < 0 || count > 10) return 0;
        return count;
    }

    static bool SafeGetMouseButtonDown(int32_t button) {
        if (!s_Input_GetMouseButtonDown) return false;
        return s_Input_GetMouseButtonDown(button, nullptr);
    }

    static Vector3 SafeGetMousePosition() {
        Vector3 pos{ -1.0f, -1.0f, 0.0f };
        if (!s_Input_get_mousePosition) return pos;
#ifdef _WIN32
        s_Input_get_mousePosition(&pos, nullptr);
#else
        pos = s_Input_get_mousePosition(nullptr);
#endif
        return pos;
    }

    static int32_t SafeGetScreenHeight() {
        if (!s_Screen_get_height) return 1080;
        int32_t h = s_Screen_get_height(nullptr);
        return h > 0 ? h : 1080;
    }

    static void PollMenuGesture() {
        static auto s_lastPollTime = std::chrono::steady_clock::time_point{};
        auto now = std::chrono::steady_clock::now();
        if (s_lastPollTime.time_since_epoch().count() != 0 &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastPollTime).count() < 16) {
            return;
        }
        s_lastPollTime = now;

#ifdef __ANDROID__
        static auto s_lastTriggerCheck = std::chrono::steady_clock::time_point{};
        if (s_lastTriggerCheck.time_since_epoch().count() == 0 ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastTriggerCheck).count() >= 200) {
            s_lastTriggerCheck = now;
            std::string triggerFile = Config::GetModDirectory() + "/.toggle_menu";
            if (access(triggerFile.c_str(), F_OK) == 0) {
                unlink(triggerFile.c_str());
                Logger::Log("[UI] .toggle_menu trigger file detected, toggling in-game menu");
                ToggleInGameMenu();
                return;
            }
        }
#endif

        // 1. Primary Gesture: 4-Finger 4x Tap within 2.5 seconds (R2)
        static bool s_fourFingerArmed = false;
        static int s_fourFingerTapCount = 0;
        static auto s_firstFourFingerTapTime = std::chrono::steady_clock::time_point{};

        int32_t touches = SafeGetActiveTouchCount();
        if (touches >= 4 && touches <= 10) {
            if (!s_fourFingerArmed) {
                s_fourFingerArmed = true;
                if (s_fourFingerTapCount == 0 ||
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - s_firstFourFingerTapTime).count() > 2500) {
                    s_fourFingerTapCount = 1;
                    s_firstFourFingerTapTime = now;
                } else {
                    s_fourFingerTapCount++;
                }
                char buf[96];
                snprintf(buf, sizeof(buf), "[UI] 4-finger tap gesture detected (%d/4)", s_fourFingerTapCount);
                Logger::Log(buf);
                if (s_fourFingerTapCount >= 4) {
                    s_fourFingerTapCount = 0;
                    s_fourFingerArmed = false;
                    Logger::Log("[UI] Opening DaringTact menu via 4-finger 4x tap!");
                    ToggleInGameMenu();
                    return;
                }
            }
        } else {
            // Disarm on ANY touch count < 4
            s_fourFingerArmed = false;
            if (s_fourFingerTapCount > 0 &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - s_firstFourFingerTapTime).count() > 2500) {
                s_fourFingerTapCount = 0;
            }
        }

        // 2. Secondary Gesture: Top-Left Corner (180x180 px) 5x Tap within 3.0 seconds
        if (Config::Current.enable_corner_gesture) {
            static int s_cornerTapCount = 0;
            static auto s_firstCornerTapTime = std::chrono::steady_clock::time_point{};

            if (touches <= 1 && SafeGetMouseButtonDown(0)) {
                Vector3 pos = SafeGetMousePosition();
                int32_t screenH = SafeGetScreenHeight();
                if (pos.x >= 0.0f && pos.x <= 180.0f && pos.y >= (float)(screenH - 180) && pos.y <= (float)screenH) {
                    if (s_cornerTapCount == 0 ||
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - s_firstCornerTapTime).count() > 3000) {
                        s_cornerTapCount = 1;
                        s_firstCornerTapTime = now;
                    } else {
                        s_cornerTapCount++;
                    }
                    if (s_cornerTapCount >= 5) {
                        s_cornerTapCount = 0;
                        Logger::Log("[UI] Opening DaringTact menu via top-left corner 5x tap!");
                        ToggleInGameMenu();
                    }
                } else {
                    s_cornerTapCount = 0;
                }
            }
        }
    }

    void TickMovieSubtitles();

    static void Hook_UILabel_ProcessText2(Il2CppObject* this_ptr, bool legacyMode, bool full, void* method);

    static void FlushPendingLabelReapply() {
        std::vector<Il2CppObject*> pending;
        {
            std::lock_guard<std::mutex> lock(s_pendingOnFillMutex);
            if (s_pendingOnFillReapply.empty()) return;
            pending.swap(s_pendingOnFillReapply);
            s_pendingOnFillSet.clear();
        }
        for (Il2CppObject* lbl : pending) {
            if (!lbl || !SafeIsUnityObjectAlive(lbl)) continue;
            void* cachedPtr = TryGetUnityCachedPtr(lbl);
            if (!cachedPtr) continue;

            StoryLabelKind kind = GetStoryLabelKind(lbl);
            if (kind != StoryLabelKind::None) {
                if (kind == StoryLabelKind::Dialogue) {
                    ApplyStoryLabelSettings(lbl, "story_dialogue");
                } else if (kind == StoryLabelKind::SpeakerName) {
                    ApplyStoryLabelSettings(lbl, "story_name");
                }
                if (o_UILabel_ProcessText2) {
                    ScopedLabelRefreshGuard guard;
                    o_UILabel_ProcessText2(lbl, false, true, nullptr);
                }
                CallLabelMarkAsChanged(lbl);
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(s_trackedMutex);
                auto it = s_trackedLabels.find(lbl);
                if (it != s_trackedLabels.end() && it->second.cachedPtr == cachedPtr) {
                    if (!it->second.lastAppliedText.empty()) {
                        ApplyTextSettingsToLabel(lbl, it->second, true, it->second.lastAppliedText);
                    } else {
                        ApplyTextSettingsToLabel(lbl, it->second, false);
                    }
                }
            }
            if (o_UILabel_ProcessText2) {
                Hook_UILabel_ProcessText2(lbl, false, true, nullptr);
            }
            CallLabelMarkAsChanged(lbl);
        }
    }

    static void Hook_UIPanel_LateUpdate(Il2CppObject* this_ptr, void* method) {
        static auto s_lastLateUpdateFrame = std::chrono::steady_clock::time_point{};
        auto now = std::chrono::steady_clock::now();
        bool isNewFrame = (s_lastLateUpdateFrame.time_since_epoch().count() == 0 ||
                           std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastLateUpdateFrame).count() >= 7);

        if (isNewFrame) {
            s_lastLateUpdateFrame = now;
            PollMenuGesture();
            if (s_pendingLabelRefresh.exchange(false)) {
                RefreshActiveLabelsOnMainThread();
            }
            GraphicsHook::MaintainMenuFps();
            TickMovieSubtitles();
            PluginManager::Update();
        }

        if (t_inPanelLateUpdateDepth == 0 && t_inOnFillDepth == 0) {
            FlushPendingLabelReapply();
        }
        if (o_UIPanel_LateUpdate) {
            ScopedPanelLateUpdateGuard panelGuard;
            o_UIPanel_LateUpdate(this_ptr, method);
        }
        if (t_inPanelLateUpdateDepth == 0 && t_inOnFillDepth == 0) {
            FlushPendingLabelReapply();
        }
    }

    static void Hook_UILabel_OnDisable(Il2CppObject* this_ptr, void* method) {
        if (this_ptr) {
            std::lock_guard<std::mutex> lock(s_trackedMutex);
            s_activeLabels.erase(this_ptr);
            if (!TryGetUnityCachedPtr(this_ptr)) {
                s_trackedLabels.erase(this_ptr);
            }
        }
        if (o_UILabel_OnDisable) {
            o_UILabel_OnDisable(this_ptr, method);
        }
    }

    static inline int32_t SafeGetIl2CppStringLength(Il2CppString* str) {
        if (!str) return 0;
        int32_t len = 0;
        if (!SafeReadInt32(&str->length, &len) || len <= 0 || len > (1 << 20)) return 0;
        return len;
    }

    static void Hook_UILabel_ProcessText2(Il2CppObject* this_ptr, bool legacyMode, bool full, void* method) {
        if (this_ptr && !t_inLabelRefresh) {
            StoryLabelKind kind = GetStoryLabelKind(this_ptr);
            if (kind != StoryLabelKind::None) {
                if (kind == StoryLabelKind::Dialogue) {
                    ApplyStoryLabelSettings(this_ptr, "story_dialogue");
                } else if (kind == StoryLabelKind::SpeakerName) {
                    ApplyStoryLabelSettings(this_ptr, "story_name");
                }
            } else {
                Il2CppString* curText = nullptr;
                if (TryReadLabelFields(this_ptr, &curText, nullptr, nullptr) && SafeGetIl2CppStringLength(curText) > 0) {
                    Il2CppString* newText = EvaluateLabelText(this_ptr, curText, false);
                    if (newText) {
                        TryWriteLabelFields(this_ptr, newText, false, false);
                    }
                }
            }
        }
        if (o_UILabel_ProcessText2) {
            o_UILabel_ProcessText2(this_ptr, legacyMode, full, method);
        }
    }

    static void Hook_UILabel_OnFill(Il2CppObject* this_ptr, void* verts, void* uvs, void* cols, void* method) {
        ScopedOnFillGuard onFillGuard;
        if (o_UILabel_OnFill) {
            o_UILabel_OnFill(this_ptr, verts, uvs, cols, method);
        }
    }

    static bool Hook_UIWidget_UpdateGeometry(Il2CppObject* this_ptr, int32_t frame, void* method) {
        if (!o_UIWidget_UpdateGeometry) return false;
        uint64_t genBefore = t_onFontChangedGen;
        bool ret = o_UIWidget_UpdateGeometry(this_ptr, frame, method);
        if (this_ptr && t_onFontChangedGen != genBefore) {
            // Dynamic font atlas rebuilt during UpdateGeometry/OnFill; UIWidget::UpdateGeometry clears mChanged=0
            // afterwards, which would freeze stale glyph UVs in the draw call unless re-marked and flushed.
            SafeWriteBool((void*)((uintptr_t)this_ptr + 0x60), true);
            QueuePendingLabelReapply(this_ptr);
            return true;
        }
        return ret;
    }

    static void Hook_UILabel_OnFontChanged(void* font, void* method) {
        ++t_onFontChangedGen;
        if (o_UILabel_OnFontChanged) {
            o_UILabel_OnFontChanged(font, method);
        }
    }

    static inline bool AreIl2CppStringsEqual(Il2CppString* a, Il2CppString* b) {
        if (a == b) return true;
        if (!a || !b) return false;
        int32_t lenA = 0, lenB = 0;
        if (!SafeReadInt32(&a->length, &lenA) || !SafeReadInt32(&b->length, &lenB)) return false;
        if (lenA != lenB || lenA < 0 || lenA > (1 << 20)) return false;
        if (lenA == 0) return true;
        uint16_t probe = 0;
        if (!SafeReadMemory(&a->chars[0], &probe) || !SafeReadMemory(&a->chars[lenA - 1], &probe)) return false;
        if (!SafeReadMemory(&b->chars[0], &probe) || !SafeReadMemory(&b->chars[lenB - 1], &probe)) return false;
        return memcmp(a->chars, b->chars, (size_t)lenA * sizeof(uint16_t)) == 0;
    }

    static inline bool HasNonAsciiUtf16(Il2CppString* str) {
        if (!str) return false;
        int32_t len = SafeGetIl2CppStringLength(str);
        if (len <= 0) return false;
        uint16_t probe = 0;
        if (!SafeReadMemory(&str->chars[0], &probe) || !SafeReadMemory(&str->chars[len - 1], &probe)) return false;
        for (int32_t i = 0; i < len; ++i) {
            if (str->chars[i] > 0x7F) return true;
        }
        return false;
    }

    static Il2CppString* TranslateLabelSetTextValue(Il2CppObject* this_ptr, Il2CppString* curText, Il2CppString* value, bool& skipCall) {
        skipCall = false;
        if (curText && value && AreIl2CppStringsEqual(curText, value) && !HasNonAsciiUtf16(value)) {
            skipCall = true;
            return value; // Identical ASCII text, skip re-evaluating to prevent flicker
        }

        if (SafeGetIl2CppStringLength(value) > 0) {
            Il2CppString* newText = EvaluateLabelText(this_ptr, value, true);
            if (newText && SafeGetIl2CppStringLength(newText) > 0) {
                std::string newUtf8 = Il2CppUtils::Il2CppStringToUtf8(newText);
                if (!IsEmptyOrWhitespace(newUtf8)) {
                    value = newText;
                }
            }
        }

        if (curText && value && AreIl2CppStringsEqual(curText, value)) {
            skipCall = true; // Identical after translation, skip redundant NGUI geometry clear
        }
        return value;
    }

    static void Hook_UILabel_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        if (!this_ptr || t_inLabelRefresh || IsStoryLabel(this_ptr)) {
            if (o_UILabel_set_text) o_UILabel_set_text(this_ptr, value, method);
            return;
        }

        Il2CppString* curText = nullptr;
        TryReadLabelFields(this_ptr, &curText, nullptr, nullptr);
        bool skipCall = false;
        value = TranslateLabelSetTextValue(this_ptr, curText, value, skipCall);
        if (skipCall) return;

        if (o_UILabel_set_text) {
            o_UILabel_set_text(this_ptr, value, method);
        }
    }

    static void Hook_CustomUILabel_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        if (this_ptr && !s_customUILabelKlass) {
            s_customUILabelKlass = TryGetObjectKlass(this_ptr);
        }
        if (!this_ptr || t_inLabelRefresh || IsStoryLabel(this_ptr)) {
            if (o_CustomUILabel_set_text) o_CustomUILabel_set_text(this_ptr, value, method);
            return;
        }

        Il2CppString* curText = nullptr;
        TryReadLabelFields(this_ptr, &curText, nullptr, nullptr);
        bool skipCall = false;
        value = TranslateLabelSetTextValue(this_ptr, curText, value, skipCall);
        if (skipCall) return;

        if (o_CustomUILabel_set_text) {
            o_CustomUILabel_set_text(this_ptr, value, method);
        }
    }

    void LogSubtitleLabelDiagnostics(const char* tag, void* label) {
        if (!label) return;
        Il2CppObject* obj = (Il2CppObject*)label;
        if (!TryGetUnityCachedPtr(obj)) {
            char buf[128];
            snprintf(buf, sizeof(buf), "[MovieDiag:%s] label=%p cachedPtr=null", tag ? tag : "?", label);
            Logger::Log(buf);
            return;
        }
        std::string hPath = ComputeHierarchyPath(obj);
        Il2CppObject* go = SafeGetGameObject(obj);
        bool activeSelf = go ? SafeGetActiveSelf(go) : false;
        bool activeHier = go ? SafeGetActiveInHierarchy(go) : false;
        LabelLayoutFields lf{};
        bool hasLf = TryReadLabelLayout(obj, &lf);
        Il2CppString* curText = nullptr;
        TryReadLabelFields(obj, &curText, nullptr, nullptr);
        std::string curUtf8 = (curText && SafeGetIl2CppStringLength(curText) > 0)
            ? Il2CppUtils::Il2CppStringToUtf8(curText) : "";
        if (curUtf8.size() > 60) curUtf8.resize(60);
        char buf[512];
        snprintf(buf, sizeof(buf),
                 "[MovieDiag:%s] lbl=%p go=%p actSelf=%d actHier=%d path='%s' fs=%d w=%d h=%d ov=%d ml=%d ttf=%p bmp=%p txt='%s'",
                 tag ? tag : "?", label, go, activeSelf ? 1 : 0, activeHier ? 1 : 0,
                 hPath.c_str(), hasLf ? lf.fontSize : -1, hasLf ? lf.width : -1, hasLf ? lf.height : -1,
                 hasLf ? lf.overflow : -1, hasLf ? lf.maxLineCount : -1,
                 hasLf ? lf.trueTypeFont : nullptr, hasLf ? lf.bitmapFont : nullptr,
                 curUtf8.c_str());
        Logger::Log(buf);
    }

    static void EnsureSubtitleHierarchyActive(Il2CppObject* labelObj, bool active) {
        if (!labelObj || !s_Component_get_transform || !s_Transform_get_parent || !s_GameObject_SetActive) return;
        if (!TryGetUnityCachedPtr(labelObj)) return;

        // 1. Label GameObject itself
        Il2CppObject* go = SafeGetGameObject(labelObj);
        if (go && SafeGetActiveSelf(go) != active) {
            SafeSetGameObjectActive(go, active);
        }

        // 2. Ancestors: Subtitle, SubtitleArea
        Il2CppObject* trans = TryCallGetTransform(s_Component_get_transform, labelObj);
        int depth = 0;
        while (trans && depth < 4) {
            trans = TryCallGetParent(s_Transform_get_parent, trans);
            if (!trans || !TryGetUnityCachedPtr(trans)) break;

            Il2CppString* nameStr = s_Object_get_name ? TryCallGetName(s_Object_get_name, trans) : nullptr;
            std::string name = nameStr ? Il2CppUtils::Il2CppStringToUtf8(nameStr) : "";

            Il2CppObject* parentGo = SafeGetGameObject(trans);
            if (parentGo) {
                if (active) {
                    if (!SafeGetActiveSelf(parentGo)) {
                        SafeSetGameObjectActive(parentGo, true);
                    }
                } else if (name == "Subtitle") {
                    if (SafeGetActiveSelf(parentGo)) {
                        SafeSetGameObjectActive(parentGo, false);
                    }
                }
            }
            depth++;
        }
    }

    void EnsureSubtitleLabelTranslated(void* label, int32_t cueIdx, float cueTime, bool forceCueFallback) {
        if (!label || t_inLabelRefresh) return;
        if (!Config::Current.enable_story_translation && !Config::Current.enable_ui_translation) return;

        Il2CppObject* obj = (Il2CppObject*)label;
        if (!TryGetUnityCachedPtr(obj)) return;

        Il2CppString* curText = nullptr;
        TryReadLabelFields(obj, &curText, nullptr, nullptr);
        std::string origUtf8 = (curText && SafeGetIl2CppStringLength(curText) > 0)
            ? Il2CppUtils::Il2CppStringToUtf8(curText) : "";

        bool isCustom = (s_customUILabelKlass && TryGetObjectKlass(obj) == s_customUILabelKlass);

        if (forceCueFallback) {
            int activeMovieId = Translation::GetActiveMovieId();
            if (activeMovieId <= 0) {
                activeMovieId = s_movieTracker.movieId.load(std::memory_order_relaxed);
            }
            if (activeMovieId <= 0) return;
            std::vector<Translation::MovieSubtitleCue> cues;
            if (!Translation::GetMovieSubtitleCues(activeMovieId, cues) || cues.empty()) return;

            std::string desired;
            int foundIdx = -1;
            if (cueTime >= 0.0f) {
                for (const auto& c : cues) {
                    if (cueTime >= c.start_time - 0.05f && cueTime <= c.end_time + 0.05f) {
                        desired = c.text;
                        foundIdx = c.index;
                        break;
                    }
                }
            }
            if (!desired.empty()) {
                desired = NormalizeFullwidthPunctInMixedText(desired);
            }

            int prevIdx = s_movieTracker.lastCueIdx.exchange(foundIdx);
            if (foundIdx != prevIdx) {
                char cbuf[256];
                if (!desired.empty()) {
                    snprintf(cbuf, sizeof(cbuf), "[MovieDriver] CUE %d (t=%.2f): '%s'",
                             foundIdx, cueTime, desired.c_str());
                } else {
                    snprintf(cbuf, sizeof(cbuf), "[MovieDriver] CUE (empty) (t=%.2f)", cueTime);
                }
                Logger::Log(cbuf);
            }

            {
                std::lock_guard<std::mutex> lock(s_labelsMutex);
                auto it = s_lastFallbackSubtitleText.find(label);
                if (it != s_lastFallbackSubtitleText.end() && it->second == desired && origUtf8 == desired) {
                    return;
                }
                s_lastFallbackSubtitleText[label] = desired;
            }

            if (!desired.empty()) {
                EnsureSubtitleHierarchyActive(obj, true);
            } else {
                EnsureSubtitleHierarchyActive(obj, false);
            }
            if (origUtf8 != desired) {
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(desired);
                if (trStr) {
                    if (isCustom && o_CustomUILabel_set_text) {
                        Hook_CustomUILabel_set_text(obj, trStr, nullptr);
                    } else if (o_UILabel_set_text) {
                        Hook_UILabel_set_text(obj, trStr, nullptr);
                    }
                    curText = trStr;
                }
            }
            std::lock_guard<std::mutex> lock(s_labelsMutex);
            s_lastSubtitleLabelStr[label] = curText;
            return;
        }

        if (!curText || SafeGetIl2CppStringLength(curText) <= 0) return;

        {
            std::lock_guard<std::mutex> lock(s_labelsMutex);
            auto it = s_lastSubtitleLabelStr.find(label);
            if (it != s_lastSubtitleLabelStr.end() && it->second == curText) {
                return;
            }
        }

        if (!origUtf8.empty() && Il2CppUtils::ContainsJapanese(origUtf8)) {
            std::string tl;
            int activeMovieId = Translation::GetActiveMovieId();
            if (!Translation::TranslateMovieSubtitle(activeMovieId, cueIdx, cueTime, origUtf8, tl)) {
                std::string hPath = ComputeHierarchyPath(obj);
                if (!hPath.empty()) Translation::TranslateUIPath(hPath, origUtf8, tl);
                if (tl.empty()) Translation::TranslateText(origUtf8, tl);
            }
            if (!tl.empty() && tl != origUtf8 && !IsEmptyOrWhitespace(tl)) {
                tl = NormalizeFullwidthPunctInMixedText(tl);
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(tl);
                if (trStr) {
                    if (isCustom && o_CustomUILabel_set_text) {
                        Hook_CustomUILabel_set_text(obj, trStr, nullptr);
                    } else if (o_UILabel_set_text) {
                        Hook_UILabel_set_text(obj, trStr, nullptr);
                    }
                    curText = trStr;
                }
            }
        }

        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_lastSubtitleLabelStr[label] = curText;
    }

    static bool TryGetLiveCriMovieTime(uint32_t playerHandle, float& outTime) {
        if (playerHandle == 0) return false;

        using CriGetInstanceFn = void* (*)(const void* method);
        using CriGetSeekPosFn = float (*)(void* __this, uint32_t handle, const void* method);

        static CriGetInstanceFn s_getInstance = nullptr;
        static CriGetSeekPosFn s_getSeekPos = nullptr;
        static std::atomic<bool> s_methodsResolved{false};

        if (!s_methodsResolved.load()) {
            Il2CppClass* criClass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Cute.Cri", "MovieManager");
            if (!criClass) {
                criClass = Il2CppUtils::GetClass("Cute.Cri.dll", "Cute.Cri", "MovieManager");
            }
            if (!criClass && Il2Cpp::il2cpp_domain_get && Il2Cpp::il2cpp_domain_get_assemblies &&
                Il2Cpp::il2cpp_assembly_get_image && Il2Cpp::il2cpp_class_from_name) {
                Il2CppDomain* domain = Il2Cpp::il2cpp_domain_get();
                if (domain) {
                    size_t count = 0;
                    const Il2CppAssembly** assemblies = Il2Cpp::il2cpp_domain_get_assemblies(domain, &count);
                    for (size_t i = 0; assemblies && i < count; ++i) {
                        const Il2CppImage* img = Il2Cpp::il2cpp_assembly_get_image(assemblies[i]);
                        if (!img) continue;
                        criClass = Il2Cpp::il2cpp_class_from_name(img, "Cute.Cri", "MovieManager");
                        if (criClass) break;
                    }
                }
            }
            if (criClass) {
                s_getInstance = (CriGetInstanceFn)Il2CppUtils::GetMethodAddr(criClass, "get_Instance", 0);
                s_getSeekPos = (CriGetSeekPosFn)Il2CppUtils::GetMethodAddr(criClass, "GetSeekPositionTime", 1);
                if (s_getInstance && s_getSeekPos) {
                    s_methodsResolved.store(true);
                }
            }
        }

        if (!s_getInstance || !s_getSeekPos) return false;

#ifdef _WIN32
        __try {
            void* criMgr = s_getInstance(nullptr);
            if (!criMgr) return false;
            float t = s_getSeekPos(criMgr, playerHandle, nullptr);
            if (t >= 0.0f) {
                outTime = t;
                return true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
#else
        void* criMgr = s_getInstance(nullptr);
        if (!criMgr) return false;
        float t = s_getSeekPos(criMgr, playerHandle, nullptr);
        if (t >= 0.0f) {
            outTime = t;
            return true;
        }
#endif
        return false;
    }

    void StartMovieSubtitleTracking(int movieId, void* label, void* movieMgr, void* subMgr, uint32_t playerHandle) {
        if (movieId <= 0) {
            movieId = Translation::GetActiveMovieId();
        }
        s_movieTracker.movieId.store(movieId);
        s_movieTracker.playerHandle.store(playerHandle);
        s_movieTracker.label.store(label);
        s_movieTracker.movieMgr.store(movieMgr);
        s_movieTracker.subMgr.store(subMgr);
        s_movieTracker.startTime = std::chrono::steady_clock::now();
        s_movieTracker.lastCueIdx.store(-2);
        s_movieTracker.lastLogTime.store(-999.0f);
        s_movieTracker.loggedCriSync.store(false);
        s_movieTracker.active.store(true);

        char buf[256];
        snprintf(buf, sizeof(buf),
                 "[MovieDriver] Subtitle tracking STARTED (movieId=%d, label=%p, mm=%p, subMgr=%p, hasCues=%d)",
                 movieId, label, movieMgr, subMgr,
                 Translation::HasMovieSubtitles(movieId) ? 1 : 0);
        Logger::Log(buf);

        if (label) {
            LogSubtitleLabelDiagnostics("StartTracking", label);
            EnsureSubtitleHierarchyActive((Il2CppObject*)label, true);
        }

    }

    void StopMovieSubtitleTracking() {
        if (!s_movieTracker.active.exchange(false)) {
            return;
        }
        s_movieTracker.playerHandle.store(0);
        s_movieTracker.label.store(nullptr);
        s_movieTracker.movieMgr.store(nullptr);
        s_movieTracker.subMgr.store(nullptr);
        s_movieTracker.lastCueIdx.store(-2);
        s_movieTracker.loggedCriSync.store(false);
        ClearSubtitleLabels();
        Logger::Log("[MovieDriver] Subtitle tracking STOPPED.");
    }

    void TickMovieSubtitles() {
        if (!s_movieTracker.active.load(std::memory_order_relaxed)) {
            return;
        }
        void* label = s_movieTracker.label.load(std::memory_order_relaxed);
        if (!label) {
            void* subMgr = s_movieTracker.subMgr.load(std::memory_order_relaxed);
            if (subMgr) {
                static std::atomic<size_t> s_offSubLbl{0}, s_offOvrLbl{0}, s_offUseLbl{0};
                static std::atomic<bool> s_subFieldsResolved{false};
                if (!s_subFieldsResolved.load(std::memory_order_acquire)) {
                    size_t oSub = 0x20, oOvr = 0x38, oUse = 0x48;
                    if (Il2Cpp::il2cpp_object_get_class && Il2Cpp::il2cpp_class_get_field_from_name && Il2Cpp::il2cpp_field_get_offset) {
                        Il2CppClass* klass = Il2Cpp::il2cpp_object_get_class((Il2CppObject*)subMgr);
                        if (klass) {
                            if (FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(klass, "subTitleLabel")) oSub = Il2Cpp::il2cpp_field_get_offset(f);
                            if (FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(klass, "overrideSubtitleLabel")) oOvr = Il2Cpp::il2cpp_field_get_offset(f);
                            if (FieldInfo* f = Il2Cpp::il2cpp_class_get_field_from_name(klass, "useLabel")) oUse = Il2Cpp::il2cpp_field_get_offset(f);
                        }
                    }
                    s_offSubLbl.store(oSub, std::memory_order_relaxed);
                    s_offOvrLbl.store(oOvr, std::memory_order_relaxed);
                    s_offUseLbl.store(oUse, std::memory_order_relaxed);
                    s_subFieldsResolved.store(true, std::memory_order_release);
                }
                void* pSubLbl = nullptr;
                void* pOvrLbl = nullptr;
                void* pUseLbl = nullptr;
                SafeReadPtr((const void*)((uintptr_t)subMgr + s_offSubLbl.load(std::memory_order_relaxed)), &pSubLbl);
                SafeReadPtr((const void*)((uintptr_t)subMgr + s_offOvrLbl.load(std::memory_order_relaxed)), &pOvrLbl);
                SafeReadPtr((const void*)((uintptr_t)subMgr + s_offUseLbl.load(std::memory_order_relaxed)), &pUseLbl);
                label = pUseLbl ? pUseLbl : (pOvrLbl ? pOvrLbl : pSubLbl);
                if (label) {
                    s_movieTracker.label.store(label);
                    SetSubtitleLabels(pSubLbl, pOvrLbl, label);
                }
            }
            if (!label) return;
        }

        int movieId = s_movieTracker.movieId.load(std::memory_order_relaxed);
        if (movieId <= 0) {
            movieId = Translation::GetActiveMovieId();
            if (movieId <= 0) return;
            s_movieTracker.movieId.store(movieId);
        }

        float time = 0.0f;
        uint32_t handle = s_movieTracker.playerHandle.load();
        bool usingCri = TryGetLiveCriMovieTime(handle, time);
        if (usingCri) {
            if (!s_movieTracker.loggedCriSync.exchange(true)) {
                char buf[160];
                snprintf(buf, sizeof(buf), "[MovieDriver] Synced to Cute.Cri.MovieManager (handle=%u, t=%.2f)", handle, time);
                Logger::Log(buf);
            }
        } else {
            auto now = std::chrono::steady_clock::now();
            time = std::chrono::duration<float>(now - s_movieTracker.startTime).count();
        }

        float prevLog = s_movieTracker.lastLogTime.load(std::memory_order_relaxed);
        float delta = time - prevLog;
        if (delta >= 3.0f || delta <= -3.0f) {
            s_movieTracker.lastLogTime.store(time, std::memory_order_relaxed);
            char buf[192];
            snprintf(buf, sizeof(buf), "[MovieDriver] Tick(t=%.2f, %s) movieId=%d lbl=%p lastCue=%d",
                     time, usingCri ? "cri" : "wall", movieId, label, s_movieTracker.lastCueIdx.load());
            Logger::Log(buf);
        }

        EnsureSubtitleLabelTranslated(label, -1, time, true);
    }

    static Il2CppString* ProcessTextComponent(Il2CppObject* this_ptr, Il2CppString* value) {
        if (this_ptr && SafeGetIl2CppStringLength(value) > 0) {
            std::string original = Il2CppUtils::Il2CppStringToUtf8(value);
            if (!original.empty() && Il2CppUtils::ContainsJapanese(original)) {
                std::string path = ComputeHierarchyPath(this_ptr);
                std::string translated;
                if (Config::Current.enable_ui_translation &&
                    ((!path.empty() && Translation::TranslateUIPath(path, original, translated)) ||
                     Translation::TranslateText(original, translated))) {
                    if (translated != original && !IsEmptyOrWhitespace(translated)) {
                        translated = NormalizeFullwidthPunctInMixedText(translated);
                        Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                        if (trStr) return trStr;
                    }
                } else if (Config::Current.dump_missing_strings &&
                           !path.empty() &&
                           Translation::GetActiveStoryId() == 0 &&
                           !Translation::IsKnownDynamicString(original)) {
                    Translation::DumpUIPath(path, original);
                }
            }
        }
        return value;
    }

    static void Hook_UIText_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        value = ProcessTextComponent(this_ptr, value);
        if (o_UIText_set_text) {
            o_UIText_set_text(this_ptr, value, method);
        }
    }

    static void Hook_TMP_Text_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        value = ProcessTextComponent(this_ptr, value);
        if (o_TMP_Text_set_text) {
            o_TMP_Text_set_text(this_ptr, value, method);
        }
    }

    static void Hook_TMP_Text_SetText1(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        value = ProcessTextComponent(this_ptr, value);
        if (o_TMP_Text_SetText1) {
            o_TMP_Text_SetText1(this_ptr, value, method);
        }
    }

    static void Hook_TMP_Text_SetText2(Il2CppObject* this_ptr, Il2CppString* value, bool syncTextInputBox, void* method) {
        value = ProcessTextComponent(this_ptr, value);
        if (o_TMP_Text_SetText2) {
            o_TMP_Text_SetText2(this_ptr, value, syncTextInputBox, method);
        }
    }

    static void Hook_TextMesh_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        value = ProcessTextComponent(this_ptr, value);
        if (o_TextMesh_set_text) {
            o_TextMesh_set_text(this_ptr, value, method);
        }
    }

    static void ExtractFormatPlaceholders(const std::string& text,
                                         std::vector<std::string>& csPlaceholders,
                                         std::vector<std::string>& printfPlaceholders) {
        size_t i = 0;
        const size_t n = text.size();
        while (i < n) {
            if (text[i] == '{') {
                if (i + 1 < n && text[i + 1] == '{') {
                    i += 2;
                    continue;
                }
                size_t close = text.find('}', i + 1);
                if (close != std::string::npos) {
                    std::string inner = text.substr(i + 1, close - i - 1);
                    if (!inner.empty()) {
                        bool valid = true;
                        for (char c : inner) {
                            if (c == '{' || c == '\n' || c == '\r') {
                                valid = false;
                                break;
                            }
                        }
                        if (valid) {
                            csPlaceholders.push_back(inner);
                        }
                    }
                    i = close + 1;
                    continue;
                }
            } else if (text[i] == '%') {
                if (i + 1 < n && text[i + 1] == '%') {
                    i += 2;
                    continue;
                }
                size_t j = i + 1;
                while (j < n && (text[j] == '-' || text[j] == '+' || text[j] == '#' ||
                                 text[j] == '.' || (text[j] >= '0' && text[j] <= '9'))) {
                    j++;
                }
                if (j < n && ((text[j] >= 'a' && text[j] <= 'z') || (text[j] >= 'A' && text[j] <= 'Z'))) {
                    printfPlaceholders.push_back(text.substr(i, j - i + 1));
                    i = j + 1;
                    continue;
                }
            }
            i++;
        }
    }

    static bool VerifyFormatPlaceholderParity(const std::string& orig, const std::string& trans) {
        std::vector<std::string> origCS, transCS;
        std::vector<std::string> origPF, transPF;

        ExtractFormatPlaceholders(orig, origCS, origPF);
        ExtractFormatPlaceholders(trans, transCS, transPF);

        std::sort(origCS.begin(), origCS.end());
        std::sort(transCS.begin(), transCS.end());
        if (origCS != transCS) return false;

        std::sort(origPF.begin(), origPF.end());
        std::sort(transPF.begin(), transPF.end());
        if (origPF != transPF) return false;

        return true;
    }

    static bool TryTranslateConstTextWildcard(int32_t textId, const std::string& origUtf8, std::string& translated) {
        switch (textId) {
            case 1264528800:
            case 1396196809:
            case 1494424835:
            case 1422318528:
            case 1626577707:
            case 1857597950:
                return false;
            default:
                if (Translation::TranslateUIPath("*", origUtf8, translated) &&
                    VerifyFormatPlaceholderParity(origUtf8, translated)) {
                    return true;
                }
                return false;
        }
    }

    static Il2CppString* ProcessConstTextResult(int32_t textId, Il2CppString* origResult) {
        std::string origUtf8;
        if (SafeGetIl2CppStringLength(origResult) > 0) {
            origUtf8 = Il2CppUtils::Il2CppStringToUtf8(origResult);
            if (!origUtf8.empty() && Il2CppUtils::ContainsJapanese(origUtf8)) {
                Translation::MarkKnownDynamicString(origUtf8);
                if (Config::Current.dump_missing_strings) {
                    Translation::DumpConstText(textId, origUtf8);
                }
            }
        }

        if (Config::Current.enable_ui_translation) {
            std::string translated;
            bool gotTranslation = Translation::TranslateConstText(textId, translated);
            if (gotTranslation && !origUtf8.empty()) {
                if (!VerifyFormatPlaceholderParity(origUtf8, translated)) {
                    gotTranslation = false;
                }
            }
            if (!gotTranslation && !origUtf8.empty()) {
                gotTranslation = TryTranslateConstTextWildcard(textId, origUtf8, translated);
            }
            if (gotTranslation && !IsEmptyOrWhitespace(translated)) {
                translated = NormalizeFullwidthPunctInMixedText(translated);
                Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                if (trStr) {
                    t_lastConstText.returnedPtr = trStr;
                    t_lastConstText.returnedUtf8 = translated;
                    t_lastConstText.origJp = origUtf8;
                    t_lastConstText.textId = textId;
                    return trStr;
                }
            }
        }

        if (!origUtf8.empty()) {
            t_lastConstText.returnedPtr = origResult;
            t_lastConstText.returnedUtf8 = origUtf8;
            t_lastConstText.origJp = origUtf8;
            t_lastConstText.textId = textId;
        }
        return origResult;
    }

    static Il2CppString* Hook_ConstText_Name(int32_t textId, void* method) {
        Il2CppString* origResult = o_ConstText_Name ? o_ConstText_Name(textId, method) : nullptr;
        return ProcessConstTextResult(textId, origResult);
    }

    static Il2CppString* Hook_ConstText_GetText(int32_t textId, void* method) {
        Il2CppString* origResult = o_ConstText_GetText ? o_ConstText_GetText(textId, method) : nullptr;
        return ProcessConstTextResult(textId, origResult);
    }

    static Il2CppString* Hook_ConstText_Format(int32_t textId, void* args, void* method) {
        Il2CppString* res = o_ConstText_Format ? o_ConstText_Format(textId, args, method) : nullptr;
        if (!res || SafeGetIl2CppStringLength(res) <= 0) return res;

        std::string formatted = Il2CppUtils::Il2CppStringToUtf8(res);
        if (formatted.empty()) return res;

        bool hasJp = Il2CppUtils::ContainsJapanese(formatted);
        if (hasJp) {
            Translation::MarkKnownDynamicString(formatted);
            if (Config::Current.enable_ui_translation) {
                std::string translated;
                bool gotTranslation = false;
                std::string origTemplate;
                if (t_lastConstText.textId == textId && !t_lastConstText.origJp.empty()) {
                    origTemplate = t_lastConstText.origJp;
                } else if (o_ConstText_GetText) {
                    Il2CppString* sTmpl = o_ConstText_GetText(textId, nullptr);
                    if (sTmpl) origTemplate = Il2CppUtils::Il2CppStringToUtf8(sTmpl);
                } else if (o_ConstText_Name) {
                    Il2CppString* sTmpl = o_ConstText_Name(textId, nullptr);
                    if (sTmpl) origTemplate = Il2CppUtils::Il2CppStringToUtf8(sTmpl);
                }

                if (Translation::TranslateConstText(textId, translated)) {
                    const std::string& parityTemplate = !origTemplate.empty() ? origTemplate : formatted;
                    if (VerifyFormatPlaceholderParity(parityTemplate, translated)) {
                        gotTranslation = true;
                        bool isSingleZeroArg = (origTemplate.find("{1") == std::string::npos && translated.find("{1") == std::string::npos);
                        if (isSingleZeroArg && translated.find('{') != std::string::npos && !origTemplate.empty()) {
                            size_t pPos = origTemplate.find("{0");
                            if (pPos != std::string::npos) {
                                size_t pEnd = origTemplate.find('}', pPos);
                                if (pEnd != std::string::npos) {
                                    std::string prefix = origTemplate.substr(0, pPos);
                                    std::string suffix = origTemplate.substr(pEnd + 1);
                                    std::string arg = formatted;
                                    if (!prefix.empty() && arg.rfind(prefix, 0) == 0) {
                                        arg.erase(0, prefix.length());
                                    }
                                    if (!suffix.empty() && arg.length() >= suffix.length() &&
                                        arg.compare(arg.length() - suffix.length(), suffix.length(), suffix) == 0) {
                                        arg.erase(arg.length() - suffix.length());
                                    }
                                    std::string transArg;
                                    if (Translation::TranslateText(arg, transArg) && !transArg.empty()) {
                                        arg = transArg;
                                    }
                                    size_t tPos = translated.find("{0");
                                    if (tPos != std::string::npos) {
                                        size_t tEnd = translated.find('}', tPos);
                                        if (tEnd != std::string::npos) {
                                            translated.replace(tPos, tEnd - tPos + 1, arg);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                if (!gotTranslation) {
                    gotTranslation = TryTranslateConstTextWildcard(textId, formatted, translated);
                }
                if (!gotTranslation) {
                    gotTranslation = Translation::TranslateText(formatted, translated);
                    if (gotTranslation && !VerifyFormatPlaceholderParity(formatted, translated)) {
                        gotTranslation = false;
                    }
                }
                if (gotTranslation && !translated.empty() && !IsEmptyOrWhitespace(translated)) {
                    translated = NormalizeFullwidthPunctInMixedText(translated);
                    Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                    if (trStr) return trStr;
                }
            }
        }

        std::string normalized = NormalizeFullwidthPunctInMixedText(formatted);
        if (normalized != formatted) {
            Il2CppString* normStr = Il2CppUtils::Utf8ToIl2CppString(normalized);
            if (normStr) return normStr;
        }

        return res;
    }

    static void Hook_PartsEquipmentDetail_setInfoStatusAndUI(Il2CppObject* this_ptr, void* method) {
        if (!this_ptr) {
            if (o_PartsEquipmentDetail_setInfoStatusAndUI) o_PartsEquipmentDetail_setInfoStatusAndUI(this_ptr, method);
            return;
        }

        Il2CppObject* alertTable = nullptr;
        SafeReadMemory((const void*)((uintptr_t)this_ptr + 0x80), &alertTable);
        Il2CppObject* alertGo = SafeGetGameObject(alertTable);
        bool wasActive = alertGo ? SafeGetActiveSelf(alertGo) : false;

        t_inPartsEquipmentSetInfo = true;
        t_alertCalledInSetInfo = false;
        t_alertTableWasActive = wasActive;
        t_currentPartsEquipmentDetail = this_ptr;

        if (o_PartsEquipmentDetail_setInfoStatusAndUI) {
            o_PartsEquipmentDetail_setInfoStatusAndUI(this_ptr, method);
        }

        // If alertTable was active beforehand, and setAlert was NOT called during setInfoStatusAndUI:
        // deactivate it now as the game intended for non-alerting equipment
        if (wasActive && !t_alertCalledInSetInfo) {
            if (alertTable && o_ExtensionMethods_SetActiveWithCheck_Mono) {
                o_ExtensionMethods_SetActiveWithCheck_Mono(alertTable, false, nullptr);
            } else if (alertGo && o_ExtensionMethods_SetActiveWithCheck_Go) {
                o_ExtensionMethods_SetActiveWithCheck_Go(alertGo, false, nullptr);
            }
        }

        t_inPartsEquipmentSetInfo = false;
        t_alertCalledInSetInfo = false;
        t_alertTableWasActive = false;
        t_currentPartsEquipmentDetail = nullptr;
    }

    static void Hook_PartsEquipmentDetail_setAlert(Il2CppObject* this_ptr, bool icon, int32_t textId, void* arg, void* method) {
        if (t_inPartsEquipmentSetInfo) {
            t_alertCalledInSetInfo = true;
        }
        if (o_PartsEquipmentDetail_setAlert) {
            o_PartsEquipmentDetail_setAlert(this_ptr, icon, textId, arg, method);
        }
    }

    static void Hook_ExtensionMethods_SetActiveWithCheck_Mono(Il2CppObject* self, bool isActive, void* method) {
        if (t_inPartsEquipmentSetInfo && !isActive && t_currentPartsEquipmentDetail) {
            Il2CppObject* alertTable = nullptr;
            if (SafeReadMemory((const void*)((uintptr_t)t_currentPartsEquipmentDetail + 0x80), &alertTable) &&
                self == alertTable && t_alertTableWasActive) {
                // Defer deactivation! If setAlert is called in this same update, alertTable stays active and does not flicker.
                return;
            }
        }
        if (o_ExtensionMethods_SetActiveWithCheck_Mono) {
            o_ExtensionMethods_SetActiveWithCheck_Mono(self, isActive, method);
        }
    }

    static void Hook_ExtensionMethods_SetActiveWithCheck_Go(Il2CppObject* self, bool isActive, void* method) {
        if (t_inPartsEquipmentSetInfo && !isActive && t_currentPartsEquipmentDetail) {
            Il2CppObject* alertTable = nullptr;
            if (SafeReadMemory((const void*)((uintptr_t)t_currentPartsEquipmentDetail + 0x80), &alertTable)) {
                Il2CppObject* alertGo = SafeGetGameObject(alertTable);
                if (self == alertGo && t_alertTableWasActive) {
                    // Defer deactivation!
                    return;
                }
            }
        }
        if (o_ExtensionMethods_SetActiveWithCheck_Go) {
            o_ExtensionMethods_SetActiveWithCheck_Go(self, isActive, method);
        }
    }

    static void Hook_CustomUILabel_SetText(Il2CppObject* this_ptr, Il2CppString* str, void* args, void* method) {
        if (!this_ptr) {
            if (o_CustomUILabel_SetText) o_CustomUILabel_SetText(this_ptr, str, args, method);
            return;
        }

        // When args is null and text is already identical to str:
        // unmodded SetText calls MarkAsChanged() which wipes the geometry.
        // Translate non-story strings here too in case SetText writes mText directly without set_text.
        if (!args && str && !IsStoryLabel(this_ptr)) {
            Il2CppString* curText = nullptr;
            TryReadLabelFields(this_ptr, &curText, nullptr, nullptr);
            bool skipCall = false;
            str = TranslateLabelSetTextValue(this_ptr, curText, str, skipCall);
            if (skipCall) {
                SafeWriteBool((void*)((uintptr_t)this_ptr + 0x298), true); // isInit = true
                return;
            }
        }

        if (o_CustomUILabel_SetText) {
            o_CustomUILabel_SetText(this_ptr, str, args, method);
        }
    }

    bool Install() {
        s_Component_get_transform = (GetTransformFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform", 0);
        s_Transform_get_parent = (GetParentFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent", 0);
        s_Object_get_name = (GetNameFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name", 0);
        s_Transform_get_localPosition = (GetLocalPositionFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition", 0);
        s_Transform_set_localPosition = (SetLocalPositionFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "set_localPosition", 1);
        s_customUILabelKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "CustomUILabel");

        // Resolve Input / Screen / UICamera for 4-finger 4x tap and corner 5x tap menu gestures
        s_Input_get_touchCount = (StaticInt0Fn)Il2CppUtils::GetMethodAddr("UnityEngine.InputLegacyModule.dll", "UnityEngine", "Input", "get_touchCount", 0);
        if (!s_Input_get_touchCount) {
            s_Input_get_touchCount = (StaticInt0Fn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Input", "get_touchCount", 0);
        }
        if (!s_Input_get_touchCount && Il2Cpp::il2cpp_resolve_icall) {
            s_Input_get_touchCount = (StaticInt0Fn)Il2Cpp::il2cpp_resolve_icall("UnityEngine.Input::get_touchCount()");
        }
        s_UICamera_CountInputSources = (StaticInt0Fn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UICamera", "CountInputSources", 0);

        s_Input_GetMouseButtonDown = (StaticInt1BoolFn)Il2CppUtils::GetMethodAddr("UnityEngine.InputLegacyModule.dll", "UnityEngine", "Input", "GetMouseButtonDown", 1);
        if (!s_Input_GetMouseButtonDown) {
            s_Input_GetMouseButtonDown = (StaticInt1BoolFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Input", "GetMouseButtonDown", 1);
        }
        if (!s_Input_GetMouseButtonDown && Il2Cpp::il2cpp_resolve_icall) {
            s_Input_GetMouseButtonDown = (StaticInt1BoolFn)Il2Cpp::il2cpp_resolve_icall("UnityEngine.Input::GetMouseButtonDown(System.Int32)");
        }

        s_Input_get_mousePosition = (GetMousePositionFn)Il2CppUtils::GetMethodAddr("UnityEngine.InputLegacyModule.dll", "UnityEngine", "Input", "get_mousePosition", 0);
        if (!s_Input_get_mousePosition) {
            s_Input_get_mousePosition = (GetMousePositionFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Input", "get_mousePosition", 0);
        }
        s_Screen_get_height = (StaticInt0Fn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Screen", "get_height", 0);
        if (!s_Screen_get_height && Il2Cpp::il2cpp_resolve_icall) {
            s_Screen_get_height = (StaticInt0Fn)Il2Cpp::il2cpp_resolve_icall("UnityEngine.Screen::get_height()");
        }
        if (s_Input_get_touchCount || s_UICamera_CountInputSources) {
            Logger::Log("[UI] Resolved touch/gesture input resolvers (4-finger 4x tap & corner 5x tap ready)!");
        }

        FontManager::Init();
        TextSettingManager::Init();

        // Resolve UILabel setters and methods
        s_UILabel_set_trueTypeFont = (SetObjectFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_trueTypeFont", 1);
        s_UILabel_set_bitmapFont = (SetObjectFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_bitmapFont", 1);
        s_UILabel_set_material = (SetObjectFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_material", 1);
        s_UILabel_MarkAsChanged = (VoidMethodFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "MarkAsChanged", 0);

        // Resolve UIWidget width/height
        s_UIWidget_set_width = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "set_width", 1);
        s_UIWidget_set_height = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "set_height", 1);
        s_UIWidget_CreatePanel = (PtrMethod0Fn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "CreatePanel", 0);

        // Resolve and hook UIFont
        p_UIFont_set_dynamicFont = (UIFont_set_dynamicFontFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIFont", "set_dynamicFont", 1);
        void* pUIFontGetDynamicFont = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIFont", "get_dynamicFont", 0);
        if (pUIFontGetDynamicFont) {
            if (Hook::CreateHook(pUIFontGetDynamicFont, (void*)Hook_UIFont_get_dynamicFont, (void**)&o_UIFont_get_dynamicFont)) {
                Logger::Log("[UI] Successfully hooked UIFont::get_dynamicFont for global font replacement!");
            }
        }

        if (s_Component_get_transform && s_Transform_get_parent && s_Object_get_name) {
            Logger::Log("[UI] Resolved Unity Component/Transform/Object hierarchy resolvers for Stage 4!");
        }

        // UILabel::ProcessText(bool, bool) in Assembly-CSharp.dll (RVA 0x3322960)
        void* pProcessText = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "ProcessText", 2);
        if (pProcessText) {
            if (Hook::CreateHook(pProcessText, (void*)Hook_UILabel_ProcessText2, (void**)&o_UILabel_ProcessText2)) {
                Logger::Log("[UI] Successfully hooked UILabel::ProcessText(bool, bool)!");
            }
        }

        void* pUILabelOnFill = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnFill", 3);
        if (pUILabelOnFill) {
            if (Hook::CreateHook(pUILabelOnFill, (void*)Hook_UILabel_OnFill, (void**)&o_UILabel_OnFill)) {
                Logger::Log("[UI] Successfully hooked UILabel::OnFill(verts, uvs, cols)!");
            }
        }

        void* pUIWidgetUpdateGeometry = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "UpdateGeometry", 1);
        if (pUIWidgetUpdateGeometry) {
            if (Hook::CreateHook(pUIWidgetUpdateGeometry, (void*)Hook_UIWidget_UpdateGeometry, (void**)&o_UIWidget_UpdateGeometry)) {
                Logger::Log("[UI] Successfully hooked UIWidget::UpdateGeometry(frame)!");
            }
        }

        void* pUILabelOnFontChanged = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnFontChanged", 1);
        if (pUILabelOnFontChanged) {
            if (Hook::CreateHook(pUILabelOnFontChanged, (void*)Hook_UILabel_OnFontChanged, (void**)&o_UILabel_OnFontChanged)) {
                Logger::Log("[UI] Successfully hooked UILabel::OnFontChanged(Font)!");
            }
        }

        // UILabel::set_text(string) in Assembly-CSharp.dll (RVA 0x3325A70)
        void* pUILabelSetText = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_text", 1);
        if (pUILabelSetText) {
            if (Hook::CreateHook(pUILabelSetText, (void*)Hook_UILabel_set_text, (void**)&o_UILabel_set_text)) {
                Logger::Log("[UI] Successfully hooked UILabel::set_text!");
            }
        }

        // UILabel::OnDisable() in Assembly-CSharp.dll (RVA 0x3321790)
        void* pUILabelOnDisable = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "OnDisable", 0);
        if (pUILabelOnDisable) {
            if (Hook::CreateHook(pUILabelOnDisable, (void*)Hook_UILabel_OnDisable, (void**)&o_UILabel_OnDisable)) {
                Logger::Log("[UI] Successfully hooked UILabel::OnDisable!");
            }
        }

        // UIPanel::LateUpdate() in Assembly-CSharp.dll (RVA 0x3328E70)
        void* pUIPanelLateUpdate = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIPanel", "LateUpdate", 0);
        if (pUIPanelLateUpdate) {
            if (Hook::CreateHook(pUIPanelLateUpdate, (void*)Hook_UIPanel_LateUpdate, (void**)&o_UIPanel_LateUpdate)) {
                Logger::Log("[UI] Successfully hooked UIPanel::LateUpdate for live UI hot-reloading!");
            }
        }

        void* pCustomUILabelSetText = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "CustomUILabel", "set_text", 1);
        if (pCustomUILabelSetText) {
            if (Hook::CreateHook(pCustomUILabelSetText, (void*)Hook_CustomUILabel_set_text, (void**)&o_CustomUILabel_set_text)) {
                Logger::Log("[UI] Successfully hooked CustomUILabel::set_text!");
            }
        }

        void* pUITextSetText = Il2CppUtils::GetMethodAddr("UnityEngine.UI.dll", "UnityEngine.UI", "Text", "set_text", 1);
        if (pUITextSetText) {
            if (Hook::CreateHook(pUITextSetText, (void*)Hook_UIText_set_text, (void**)&o_UIText_set_text)) {
                Logger::Log("[UI] Successfully hooked UnityEngine.UI.Text::set_text!");
            }
        }

        // Elements.ConstText::Name(eTextId) for ID-based UI translation
        void* pConstTextName = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ConstText", "Name", 1);
        if (pConstTextName) {
            if (Hook::CreateHook(pConstTextName, (void*)Hook_ConstText_Name, (void**)&o_ConstText_Name)) {
                Logger::Log("[UI] Successfully hooked Elements.ConstText::Name(eTextId)!");
            }
        }

        void* pConstTextGetText = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ConstText", "GetText", 1);
        if (pConstTextGetText) {
            if (Hook::CreateHook(pConstTextGetText, (void*)Hook_ConstText_GetText, (void**)&o_ConstText_GetText)) {
                Logger::Log("[UI] Successfully hooked Elements.ConstText::GetText(eTextId)!");
            }
        }

        Il2CppClass* tmpTextKlass = Il2CppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");
        if (!tmpTextKlass) {
            tmpTextKlass = Il2CppUtils::GetClass("TextMeshPro-2017.3-1.0.56-Runtime.dll", "TMPro", "TMP_Text");
        }
        if (tmpTextKlass) {
            void* pTMPTextSetText = Il2CppUtils::GetMethodAddr(tmpTextKlass, "set_text", 1);
            if (pTMPTextSetText) {
                if (Hook::CreateHook(pTMPTextSetText, (void*)Hook_TMP_Text_set_text, (void**)&o_TMP_Text_set_text)) {
                    Logger::Log("[UI] Successfully hooked TMPro.TMP_Text::set_text!");
                }
            }
            void* iter = nullptr;
            const MethodInfo* m = nullptr;
            while ((m = Il2Cpp::il2cpp_class_get_methods(tmpTextKlass, &iter)) != nullptr) {
                const char* mName = Il2Cpp::il2cpp_method_get_name ? Il2Cpp::il2cpp_method_get_name(m) : nullptr;
                if (!mName || strcmp(mName, "SetText") != 0) continue;
                uint32_t pCount = Il2Cpp::il2cpp_method_get_param_count ? Il2Cpp::il2cpp_method_get_param_count(m) : 0;
                if (pCount != 1 && pCount != 2) continue;
                void* pPtr = Il2Cpp::il2cpp_method_get_pointer ? Il2Cpp::il2cpp_method_get_pointer(m) : nullptr;
                if (!pPtr || !Il2Cpp::il2cpp_method_get_param || !Il2Cpp::il2cpp_type_get_name) continue;
                const Il2CppType* p0 = Il2Cpp::il2cpp_method_get_param(m, 0);
                const char* t0 = p0 ? Il2Cpp::il2cpp_type_get_name(p0) : nullptr;
                if (!t0 || strcmp(t0, "System.String") != 0) continue;
                if (pCount == 1 && !o_TMP_Text_SetText1) {
                    if (Hook::CreateHook(pPtr, (void*)Hook_TMP_Text_SetText1, (void**)&o_TMP_Text_SetText1)) {
                        Logger::Log("[UI] Successfully hooked TMPro.TMP_Text::SetText(string)!");
                    }
                } else if (pCount == 2 && !o_TMP_Text_SetText2) {
                    const Il2CppType* p1 = Il2Cpp::il2cpp_method_get_param(m, 1);
                    const char* t1 = p1 ? Il2Cpp::il2cpp_type_get_name(p1) : nullptr;
                    if (t1 && strcmp(t1, "System.Boolean") == 0) {
                        if (Hook::CreateHook(pPtr, (void*)Hook_TMP_Text_SetText2, (void**)&o_TMP_Text_SetText2)) {
                            Logger::Log("[UI] Successfully hooked TMPro.TMP_Text::SetText(string, bool)!");
                        }
                    }
                }
            }
        }

        void* pTextMeshSetText = Il2CppUtils::GetMethodAddr("UnityEngine.TextRenderingModule.dll", "UnityEngine", "TextMesh", "set_text", 1);
        if (!pTextMeshSetText) {
            pTextMeshSetText = Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "TextMesh", "set_text", 1);
        }
        if (pTextMeshSetText) {
            if (Hook::CreateHook(pTextMeshSetText, (void*)Hook_TextMesh_set_text, (void**)&o_TextMesh_set_text)) {
                Logger::Log("[UI] Successfully hooked UnityEngine.TextMesh::set_text!");
            }
        }

        // Elements.ConstText::Format(eTextId, object[]) for tracking formatted ConstText strings
        void* pConstTextFormat = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "ConstText", "Format", 2);
        if (pConstTextFormat) {
            if (Hook::CreateHook(pConstTextFormat, (void*)Hook_ConstText_Format, (void**)&o_ConstText_Format)) {
                Logger::Log("[UI] Successfully hooked Elements.ConstText::Format(eTextId, object[])!");
            }
        }

        // Resolve GameObject/Component methods
        s_Component_get_gameObject = (GetGameObjectFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject", 0);
        s_GameObject_get_activeSelf = (GetActiveSelfFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeSelf", 0);
        s_GameObject_get_activeInHierarchy = (GetActiveSelfFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeInHierarchy", 0);
        s_GameObject_SetActive = (SetActiveNativeFn)Il2CppUtils::GetMethodAddr("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "SetActive", 1);

        // Elements.ExtensionMethods::SetActiveWithCheck(GameObject) and SetActiveWithCheck(MonoBehaviour)
        Il2CppClass* extMethodsKlass = Il2CppUtils::GetClass("Assembly-CSharp.dll", "Elements", "ExtensionMethods");
        if (extMethodsKlass) {
            void* iter = nullptr;
            const MethodInfo* m = nullptr;
            while ((m = Il2Cpp::il2cpp_class_get_methods(extMethodsKlass, &iter)) != nullptr) {
                const char* mName = Il2Cpp::il2cpp_method_get_name ? Il2Cpp::il2cpp_method_get_name(m) : nullptr;
                if (!mName || strcmp(mName, "SetActiveWithCheck") != 0) continue;
                uint32_t pCount = Il2Cpp::il2cpp_method_get_param_count ? Il2Cpp::il2cpp_method_get_param_count(m) : 0;
                if (pCount != 2) continue;
                void* pPtr = Il2Cpp::il2cpp_method_get_pointer ? Il2Cpp::il2cpp_method_get_pointer(m) : nullptr;
                if (!pPtr) continue;

                const char* paramTypeName = nullptr;
                if (Il2Cpp::il2cpp_method_get_param && Il2Cpp::il2cpp_type_get_name) {
                    const Il2CppType* pType = Il2Cpp::il2cpp_method_get_param(m, 0);
                    if (pType) paramTypeName = Il2Cpp::il2cpp_type_get_name(pType);
                }

                if (paramTypeName) {
                    if (strstr(paramTypeName, "GameObject") && !o_ExtensionMethods_SetActiveWithCheck_Go) {
                        if (Hook::CreateHook(pPtr, (void*)Hook_ExtensionMethods_SetActiveWithCheck_Go, (void**)&o_ExtensionMethods_SetActiveWithCheck_Go)) {
                            Logger::Log("[UI] Successfully hooked ExtensionMethods::SetActiveWithCheck(GameObject)!");
                        }
                    } else if (strstr(paramTypeName, "MonoBehaviour") && !o_ExtensionMethods_SetActiveWithCheck_Mono) {
                        if (Hook::CreateHook(pPtr, (void*)Hook_ExtensionMethods_SetActiveWithCheck_Mono, (void**)&o_ExtensionMethods_SetActiveWithCheck_Mono)) {
                            Logger::Log("[UI] Successfully hooked ExtensionMethods::SetActiveWithCheck(MonoBehaviour)!");
                        }
                    }
                } else {
                    if (!o_ExtensionMethods_SetActiveWithCheck_Go) {
                        if (Hook::CreateHook(pPtr, (void*)Hook_ExtensionMethods_SetActiveWithCheck_Go, (void**)&o_ExtensionMethods_SetActiveWithCheck_Go)) {
                            Logger::Log("[UI] Successfully hooked ExtensionMethods::SetActiveWithCheck(GameObject)!");
                        }
                    } else if (!o_ExtensionMethods_SetActiveWithCheck_Mono) {
                        if (Hook::CreateHook(pPtr, (void*)Hook_ExtensionMethods_SetActiveWithCheck_Mono, (void**)&o_ExtensionMethods_SetActiveWithCheck_Mono)) {
                            Logger::Log("[UI] Successfully hooked ExtensionMethods::SetActiveWithCheck(MonoBehaviour)!");
                        }
                    }
                }
            }
        }

        // Elements.PartsEquipmentDetail::setInfoStatusAndUI and setAlert
        void* pSetInfo = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "PartsEquipmentDetail", "setInfoStatusAndUI", 0);
        if (pSetInfo) {
            if (Hook::CreateHook(pSetInfo, (void*)Hook_PartsEquipmentDetail_setInfoStatusAndUI, (void**)&o_PartsEquipmentDetail_setInfoStatusAndUI)) {
                Logger::Log("[UI] Successfully hooked PartsEquipmentDetail::setInfoStatusAndUI!");
            }
        }

        void* pSetAlert = Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "Elements", "PartsEquipmentDetail", "setAlert", 3);
        if (pSetAlert) {
            if (Hook::CreateHook(pSetAlert, (void*)Hook_PartsEquipmentDetail_setAlert, (void**)&o_PartsEquipmentDetail_setAlert)) {
                Logger::Log("[UI] Successfully hooked PartsEquipmentDetail::setAlert!");
            }
        }

        // Elements.CustomUILabel::SetText(string, object[])
        if (s_customUILabelKlass) {
            void* pCustomSetText = Il2CppUtils::FindMethodAddr(s_customUILabelKlass, "SetText", 2, "_str");
            if (pCustomSetText) {
                if (Hook::CreateHook(pCustomSetText, (void*)Hook_CustomUILabel_SetText, (void**)&o_CustomUILabel_SetText)) {
                    Logger::Log("[UI] Successfully hooked CustomUILabel::SetText(string, object[])!");
                }
            }
        }

        return true;
    }
}
