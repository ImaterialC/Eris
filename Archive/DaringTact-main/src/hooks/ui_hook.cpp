#include "ui_hook.h"
#include "graphics_hook.h"
#include "hook/detour.h"
#include "il2cpp/il2cpp_utils.h"
#include "translation/translation_mgr.h"
#include "translation/font_mgr.h"
#include "translation/text_setting_mgr.h"
#include "config.h"
#include "logger.h"
#include <stdio.h>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <cctype>

namespace UIHook {
    typedef void (*SetTextFn)(Il2CppObject* this_ptr, Il2CppString* value, void* method);
    static SetTextFn o_UILabel_set_text = nullptr;
    static SetTextFn o_CustomUILabel_set_text = nullptr;
    static SetTextFn o_UIText_set_text = nullptr;

    typedef void (*ProcessText2Fn)(Il2CppObject* this_ptr, bool legacyMode, bool full, void* method);
    static ProcessText2Fn o_UILabel_ProcessText2 = nullptr;

    typedef void (*OnDisableFn)(Il2CppObject* this_ptr, void* method);
    static OnDisableFn o_UILabel_OnDisable = nullptr;

    typedef void (*LateUpdateFn)(Il2CppObject* this_ptr, void* method);
    static LateUpdateFn o_UIPanel_LateUpdate = nullptr;

    typedef Il2CppString* (*ConstTextNameFn)(int32_t textId, void* method);
    static ConstTextNameFn o_ConstText_Name = nullptr;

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
    };

#ifdef _WIN32
    typedef Vector3* (*GetLocalPositionFn)(Vector3* outVal, void* trans, const void* method);
    typedef void (*SetLocalPositionFn)(void* trans, const Vector3* val, const void* method);
#else
    typedef Vector3 (*GetLocalPositionFn)(void* trans, const void* method);
    typedef void (*SetLocalPositionFn)(void* trans, Vector3 val, const void* method);
#endif
    typedef void (*VoidMethodFn)(void* obj, const void* method);
    typedef void (*SetIntFn)(void* obj, int32_t val, const void* method);
    typedef void (*SetBoolFn)(void* obj, bool val, const void* method);
    typedef void (*SetObjectFn)(void* obj, void* val, const void* method);

    static GetTransformFn s_Component_get_transform = nullptr;
    static GetParentFn s_Transform_get_parent = nullptr;
    static GetNameFn s_Object_get_name = nullptr;
    static GetLocalPositionFn s_Transform_get_localPosition = nullptr;
    static SetLocalPositionFn s_Transform_set_localPosition = nullptr;
    static Il2CppClass* s_customUILabelKlass = nullptr;

    static SetIntFn s_UILabel_set_fontSize = nullptr;
    static SetIntFn s_UILabel_set_overflowMethod = nullptr;
    static SetIntFn s_UILabel_set_alignment = nullptr;
    static SetIntFn s_UILabel_set_maxLineCount = nullptr;
    static SetIntFn s_UILabel_set_spacingX = nullptr;
    static SetIntFn s_UILabel_set_spacingY = nullptr;
    static SetBoolFn s_UILabel_set_overflowEllipsis = nullptr;
    static SetObjectFn s_UILabel_set_trueTypeFont = nullptr;
    static SetObjectFn s_UILabel_set_bitmapFont = nullptr;
    static VoidMethodFn s_UILabel_MarkAsChanged = nullptr;

    static SetIntFn s_UIWidget_set_width = nullptr;
    static SetIntFn s_UIWidget_set_height = nullptr;

    typedef void* (*UIFont_get_dynamicFontFn)(void* this_ptr, const void* method);
    typedef void (*UIFont_set_dynamicFontFn)(void* this_ptr, void* font, const void* method);

    static UIFont_get_dynamicFontFn o_UIFont_get_dynamicFont = nullptr;
    static UIFont_set_dynamicFontFn p_UIFont_set_dynamicFont = nullptr;

    typedef Il2CppObject* (*GetGameObjectFn)(Il2CppObject* comp, const void* method);
    typedef bool (*GetActiveSelfFn)(Il2CppObject* go, const void* method);
    typedef void (*SetActiveMonoFn)(Il2CppObject* self, bool isActive, const void* method);
    typedef void (*SetActiveGoFn)(Il2CppObject* self, bool isActive, const void* method);

    static GetGameObjectFn s_Component_get_gameObject = nullptr;
    static GetActiveSelfFn s_GameObject_get_activeSelf = nullptr;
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

    static std::unordered_set<void*> s_storyLabels;
    static std::mutex s_labelsMutex;

    static std::mutex s_trackedMutex;
    static std::unordered_map<Il2CppObject*, TrackedLabelInfo> s_trackedLabels;
    static std::unordered_set<Il2CppObject*> s_activeLabels;
    static std::atomic<bool> s_pendingLabelRefresh{false};

    // Pure-C SEH helpers (no C++ objects with destructors allowed)
    static void* TryGetUnityCachedPtr(Il2CppObject* obj) {
        if (!obj) return nullptr;
        __try {
            return *(void**)((uintptr_t)obj + 0x10);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    static bool SafeIsUnityObjectAlive(void* obj) {
        if (!obj) return false;
        __try {
            return *(void**)((uintptr_t)obj + 0x10) != nullptr;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static Il2CppClass* TryGetObjectKlass(Il2CppObject* obj) {
        if (!obj) return nullptr;
        __try {
            return obj->klass;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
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

    static bool TryReadCustomUILabelTextIdInfo(Il2CppObject* obj, int32_t* outCurTextId) {
        if (!obj) return false;
        __try {
            constexpr int32_t kTextId_NONE = 1672466659;       // Elements.eTextId.NONE
            constexpr int32_t kTextId_NONE_LABEL = 1717165195; // Elements.eTextId.NONE_LABEL

            Il2CppString* strTextId = *(Il2CppString**)((uintptr_t)obj + 0x288);
            int32_t curTextId = *(int32_t*)((uintptr_t)obj + 0x294);
            if (curTextId == kTextId_NONE || curTextId == kTextId_NONE_LABEL) {
                curTextId = 0;
            }
            if (outCurTextId) *outCurTextId = curTextId;
            if (curTextId != 0) return true;
            if (strTextId && strTextId->length > 0) {
                // Ignore default "NONE" or "NONE_LABEL" serialized on CustomUILabel prefabs
                if (strTextId->length == 4 &&
                    strTextId->chars[0] == L'N' && strTextId->chars[1] == L'O' &&
                    strTextId->chars[2] == L'N' && strTextId->chars[3] == L'E') {
                    return false;
                }
                if (strTextId->length == 10 &&
                    strTextId->chars[0] == L'N' && strTextId->chars[1] == L'O' &&
                    strTextId->chars[2] == L'N' && strTextId->chars[3] == L'E' &&
                    strTextId->chars[4] == L'_') {
                    return false;
                }
                return true;
            }
            return false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool TryReadLabelFields(Il2CppObject* obj, Il2CppString** outText, bool* outIsRuby, bool* outIsDot) {
        if (!obj) return false;
        __try {
            if (outText) *outText = *(Il2CppString**)((uintptr_t)obj + 0x1A0);
            if (outIsRuby) *outIsRuby = *(bool*)((uintptr_t)obj + 0x221);
            if (outIsDot) *outIsDot = *(bool*)((uintptr_t)obj + 0x22C);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void TryWriteLabelFields(Il2CppObject* obj, Il2CppString* newText, bool isRuby, bool isDot) {
        if (!obj) return;
        __try {
            if (newText) {
                *(Il2CppString**)((uintptr_t)obj + 0x1A0) = newText;
            }
            *(bool*)((uintptr_t)obj + 0x221) = isRuby;
            *(bool*)((uintptr_t)obj + 0x22C) = isDot;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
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
        *outVal = fn(trans, nullptr);
        return true;
    }

    static bool SafeSetLocalPosition(SetLocalPositionFn fn, void* trans, const Vector3* val) {
        if (!fn || !trans || !val) return false;
        fn(trans, *val, nullptr);
        return true;
    }
#endif

    static void SafeCallVoid(VoidMethodFn fn, void* obj) {
        __try {
            if (fn && obj) fn(obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallSetInt(SetIntFn fn, void* obj, int32_t val) {
        __try {
            if (fn && obj) fn(obj, val, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallSetBool(SetBoolFn fn, void* obj, bool val) {
        __try {
            if (fn && obj) fn(obj, val, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void SafeCallSetObject(SetObjectFn fn, void* obj, void* val) {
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
        __try {
            return *(int32_t*)((uintptr_t)uiFont + 0x60);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    static bool TryReadLabelLayout(Il2CppObject* obj, LabelLayoutFields* outLayout) {
        if (!obj || !outLayout) return false;
        __try {
            outLayout->fontSize = *(int32_t*)((uintptr_t)obj + 0x1A8);
            outLayout->alignment = *(int32_t*)((uintptr_t)obj + 0x1B0);
            outLayout->maxLineCount = *(int32_t*)((uintptr_t)obj + 0x1B8);
            outLayout->overflow = *(int32_t*)((uintptr_t)obj + 0x1DC);
            outLayout->spacingX = *(int32_t*)((uintptr_t)obj + 0x20C);
            outLayout->spacingY = *(int32_t*)((uintptr_t)obj + 0x210);
            outLayout->overflowEllipsis = *(bool*)((uintptr_t)obj + 0x220);
            outLayout->width = *(int32_t*)((uintptr_t)obj + 0xAC);
            outLayout->height = *(int32_t*)((uintptr_t)obj + 0xB0);
            outLayout->trueTypeFont = *(void**)((uintptr_t)obj + 0x190);
            outLayout->bitmapFont = *(void**)((uintptr_t)obj + 0x198);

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
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool TryWriteLabelLayout(Il2CppObject* obj, const LabelLayoutFields* inLayout) {
        if (!obj || !inLayout) return false;
        __try {
            *(int32_t*)((uintptr_t)obj + 0x1A8) = inLayout->fontSize;
            *(int32_t*)((uintptr_t)obj + 0x1B0) = inLayout->alignment;
            *(int32_t*)((uintptr_t)obj + 0x1B8) = inLayout->maxLineCount;
            *(int32_t*)((uintptr_t)obj + 0x1DC) = inLayout->overflow;
            *(int32_t*)((uintptr_t)obj + 0x20C) = inLayout->spacingX;
            *(int32_t*)((uintptr_t)obj + 0x210) = inLayout->spacingY;
            *(bool*)((uintptr_t)obj + 0x220) = inLayout->overflowEllipsis;
            *(int32_t*)((uintptr_t)obj + 0xAC) = inLayout->width;
            *(int32_t*)((uintptr_t)obj + 0xB0) = inLayout->height;
            if (inLayout->trueTypeFont) {
                *(void**)((uintptr_t)obj + 0x190) = inLayout->trueTypeFont;
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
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
            if (nameStr && nameStr->length > 0) {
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

    void ClearStoryLabels() {
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        s_storyTextLabel = nullptr;
        s_storyNameLabel = nullptr;
        s_storyLabels.clear();
        s_storyLabelStates.clear();
    }

    void RequestRefreshLabels() {
        s_pendingLabelRefresh.store(true);
    }

    static bool IsStoryLabel(void* ptr) {
        if (!ptr) return false;
        std::lock_guard<std::mutex> lock(s_labelsMutex);
        return s_storyLabels.find(ptr) != s_storyLabels.end();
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

                void* curDyn = *(void**)((uintptr_t)this_ptr + 0x58);
                if (curDyn != customFont) {
                    if (s_origUIFontDynamic.find(this_ptr) == s_origUIFontDynamic.end()) {
                        s_origUIFontDynamic[this_ptr] = curDyn;
                    }
                    if (p_UIFont_set_dynamicFont) {
                        SafeCallUIFontSetDynamicFont(p_UIFont_set_dynamicFont, this_ptr, customFont);
                    } else {
                        *(void**)((uintptr_t)this_ptr + 0x58) = customFont;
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
                    *(void**)((uintptr_t)uiFont + 0x58) = fontToApply;
                }
            }
        }
        RequestRefreshLabels();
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
            state.origFontSize = *(int32_t*)((uintptr_t)lbl + 0x1A8);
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
        *(int32_t*)((uintptr_t)lbl + 0x1A8) = newSize;

        if (setting.hasSpacingY) {
            *(int32_t*)((uintptr_t)lbl + 0x210) = setting.spacingY;
        }

        if (state.hasOrigLocalPos && (setting.hasOffsetX || setting.hasOffsetY)) {
            Il2CppObject* trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
            if (trans && s_Transform_set_localPosition) {
                Vector3 newPos = state.origLocalPos;
                if (setting.hasOffsetX) newPos.x += setting.offsetX;
                if (setting.hasOffsetY) newPos.y += setting.offsetY;
                SafeSetLocalPosition(s_Transform_set_localPosition, trans, &newPos);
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
                *(void**)((uintptr_t)lbl + 0x190) = customFont;
                *(void**)((uintptr_t)lbl + 0x250) = customFont;
                *(void**)((uintptr_t)lbl + 0x198) = nullptr;
                if (fontMat) {
                    *(void**)((uintptr_t)lbl + 0x1E0) = fontMat;
                }
                *(bool*)((uintptr_t)lbl + 0x25C) = true;
                *(void**)((uintptr_t)lbl + 0x2C0) = customFont;
            }
        }
    }

    static void ApplyTextSettingsToLabel(Il2CppObject* lbl, TrackedLabelInfo& info, bool isTranslated) {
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
            // Restore original layout directly in memory
            TryWriteLabelLayout(lbl, &info.origLayout);
            if (info.origLayout.bitmapFont) {
                *(void**)((uintptr_t)lbl + 0x198) = info.origLayout.bitmapFont;
                *(void**)((uintptr_t)lbl + 0x190) = info.origLayout.trueTypeFont;
                *(void**)((uintptr_t)lbl + 0x250) = info.origLayout.trueTypeFont;
            }
            *(void**)((uintptr_t)lbl + 0x1E0) = nullptr;
            if (info.hasAppliedOffset && info.hasOrigLocalPos) {
                trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                if (trans && s_Transform_set_localPosition) {
                    SafeSetLocalPosition(s_Transform_set_localPosition, trans, &info.origLocalPos);
                }
                info.hasAppliedOffset = false;
            }
            info.hasAppliedSettings = false;
            return;
        }

        // Text settings resolution
        TextSettingManager::TextSetting setting;
        bool hasSetting = false;
        if (Config::Current.enable_text_settings) {
            hasSetting = TextSettingManager::GetSetting(info.hierarchyPath, setting);
        }

        bool dirty = false;

        // Custom font application for translated text
        if (Config::Current.enable_custom_font) {
            void* customFont = nullptr;
            if (hasSetting && !setting.font.empty()) {
                customFont = FontManager::GetFont(setting.font);
            } else {
                customFont = FontManager::GetDefaultFont();
            }

            if (customFont) {
                void* fontMat = FontManager::GetFontMaterial(customFont);

                if (*(void**)((uintptr_t)lbl + 0x190) != customFont) {
                    *(void**)((uintptr_t)lbl + 0x190) = customFont;
                    *(void**)((uintptr_t)lbl + 0x250) = customFont;
                    dirty = true;
                }
                // In NGUI, a TrueTypeFont dynamic label must have mFont == null
                // so NGUI renders with mTrueTypeFont and does not tamper with the shared UIFont!
                if (*(void**)((uintptr_t)lbl + 0x198) != nullptr) {
                    *(void**)((uintptr_t)lbl + 0x198) = nullptr;
                    dirty = true;
                }
                if (fontMat && *(void**)((uintptr_t)lbl + 0x1E0) != fontMat) {
                    *(void**)((uintptr_t)lbl + 0x1E0) = fontMat;
                    dirty = true;
                }
                if (s_customUILabelKlass && TryGetObjectKlass(lbl) == s_customUILabelKlass) {
                    if (*(void**)((uintptr_t)lbl + 0x2C0) != customFont) {
                        *(void**)((uintptr_t)lbl + 0x2C0) = customFont;
                        dirty = true;
                    }
                }
            }
        }

        if (hasSetting) {
            int32_t newFontSize = info.origLayout.fontSize;
            if (setting.hasFontSize) {
                newFontSize = setting.fontSize;
            } else if (setting.hasFontSizeScale) {
                newFontSize = (int32_t)(info.origLayout.fontSize * setting.fontSizeScale);
            }
            if (setting.hasFontSizeDelta) {
                newFontSize += setting.fontSizeDelta;
            }
            if (newFontSize < 8) newFontSize = 8;
            if (*(int32_t*)((uintptr_t)lbl + 0x1A8) != newFontSize) {
                *(int32_t*)((uintptr_t)lbl + 0x1A8) = newFontSize;
                dirty = true;
            }

            if (setting.hasOverflow && *(int32_t*)((uintptr_t)lbl + 0x1DC) != setting.overflow) {
                *(int32_t*)((uintptr_t)lbl + 0x1DC) = setting.overflow;
                dirty = true;
            }
            if (setting.hasMaxLines && *(int32_t*)((uintptr_t)lbl + 0x1B8) != setting.maxLines) {
                *(int32_t*)((uintptr_t)lbl + 0x1B8) = setting.maxLines;
                dirty = true;
            }
            if (setting.hasAlignment && *(int32_t*)((uintptr_t)lbl + 0x1B0) != setting.alignment) {
                *(int32_t*)((uintptr_t)lbl + 0x1B0) = setting.alignment;
                dirty = true;
            }
            if (setting.hasWidth && *(int32_t*)((uintptr_t)lbl + 0xAC) != setting.width) {
                *(int32_t*)((uintptr_t)lbl + 0xAC) = setting.width;
                dirty = true;
            } else if (setting.hasWidthScale) {
                int32_t scaledW = (int32_t)(info.origLayout.width * setting.widthScale);
                if (*(int32_t*)((uintptr_t)lbl + 0xAC) != scaledW) {
                    *(int32_t*)((uintptr_t)lbl + 0xAC) = scaledW;
                    dirty = true;
                }
            }
            if (setting.hasHeight && *(int32_t*)((uintptr_t)lbl + 0xB0) != setting.height) {
                *(int32_t*)((uintptr_t)lbl + 0xB0) = setting.height;
                dirty = true;
            } else if (setting.hasHeightScale) {
                int32_t scaledH = (int32_t)(info.origLayout.height * setting.heightScale);
                if (*(int32_t*)((uintptr_t)lbl + 0xB0) != scaledH) {
                    *(int32_t*)((uintptr_t)lbl + 0xB0) = scaledH;
                    dirty = true;
                }
            }
            if (setting.hasSpacingX && *(int32_t*)((uintptr_t)lbl + 0x20C) != setting.spacingX) {
                *(int32_t*)((uintptr_t)lbl + 0x20C) = setting.spacingX;
                dirty = true;
            }
            if (setting.hasSpacingY && *(int32_t*)((uintptr_t)lbl + 0x210) != setting.spacingY) {
                *(int32_t*)((uintptr_t)lbl + 0x210) = setting.spacingY;
                dirty = true;
            }
            if (setting.hasEllipsis && *(bool*)((uintptr_t)lbl + 0x220) != setting.ellipsis) {
                *(bool*)((uintptr_t)lbl + 0x220) = setting.ellipsis;
                dirty = true;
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
                        SafeSetLocalPosition(s_Transform_set_localPosition, trans, &newPos);
                        info.hasAppliedOffset = true;
                    }
                }
            } else if (info.hasAppliedOffset && info.hasOrigLocalPos) {
                // Settings no longer request an offset; restore original position
                trans = s_Component_get_transform ? TryCallGetTransform(s_Component_get_transform, lbl) : nullptr;
                if (trans && s_Transform_set_localPosition) {
                    SafeSetLocalPosition(s_Transform_set_localPosition, trans, &info.origLocalPos);
                }
                info.hasAppliedOffset = false;
            }
        }

        if (dirty) {
            *(bool*)((uintptr_t)lbl + 0x25C) = true;
        }

        info.hasAppliedSettings = true;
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

    // Evaluates and returns the replacement Il2CppString* (or nullptr if unchanged) for a UILabel/CustomUILabel
    static Il2CppString* EvaluateLabelText(Il2CppObject* this_ptr, Il2CppString* inValue, bool isFromSetText) {
        if (!this_ptr || !inValue || inValue->length <= 0) return nullptr;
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

        if (Config::Current.enable_ui_translation) {
            if (!hierarchyPath.empty() && Translation::TranslateUIPath(hierarchyPath, origJp, targetText)) {
                shouldTranslate = true;
            } else if (constTextId != 0 && Translation::TranslateConstText(constTextId, targetText)) {
                shouldTranslate = true;
            } else if (Translation::TranslateText(origJp, targetText)) {
                shouldTranslate = true;
            }
        } else if (Config::Current.enable_story_translation && Translation::GetActiveStoryId() != 0) {
            if (Translation::TranslateText(origJp, targetText)) {
                shouldTranslate = true;
            }
        }

        if (!shouldTranslate && Config::Current.dump_missing_strings) {
            if (!hierarchyPath.empty() &&
                Translation::GetActiveStoryId() == 0 &&
                !hasCustomTextId &&
                constTextId == 0 &&
                !Translation::IsKnownDynamicString(origJp) &&
                !MatchesRecentConstTextTemplate(origJp)) {
                Translation::DumpUIPath(hierarchyPath, origJp);
            }
        }

        if (shouldTranslate && !targetText.empty()) {
            {
                std::lock_guard<std::mutex> lock(s_trackedMutex);
                auto it = s_trackedLabels.find(this_ptr);
                if (it != s_trackedLabels.end()) {
                    it->second.lastAppliedText = targetText;
                    ApplyTextSettingsToLabel(this_ptr, it->second, true);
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

    static void Hook_UIPanel_LateUpdate(Il2CppObject* this_ptr, void* method) {
        if (s_pendingLabelRefresh.exchange(false)) {
            RefreshActiveLabelsOnMainThread();
        }
        GraphicsHook::MaintainMenuFps();
        if (o_UIPanel_LateUpdate) {
            o_UIPanel_LateUpdate(this_ptr, method);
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

    static void Hook_UILabel_ProcessText2(Il2CppObject* this_ptr, bool legacyMode, bool full, void* method) {
        if (this_ptr && !t_inLabelRefresh) {
            if (IsStoryLabel(this_ptr)) {
                if (this_ptr == s_storyTextLabel) {
                    ApplyStoryLabelSettings(this_ptr, "story_dialogue");
                } else if (this_ptr == s_storyNameLabel) {
                    ApplyStoryLabelSettings(this_ptr, "story_name");
                }
            } else {
                Il2CppString* curText = nullptr;
                if (TryReadLabelFields(this_ptr, &curText, nullptr, nullptr) && curText && curText->length > 0) {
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

    static inline bool AreIl2CppStringsEqual(Il2CppString* a, Il2CppString* b) {
        if (a == b) return true;
        if (!a || !b) return false;
        if (a->length != b->length) return false;
        return memcmp(a->chars, b->chars, a->length * sizeof(uint16_t)) == 0;
    }

    static void Hook_UILabel_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        if (!this_ptr || t_inLabelRefresh || IsStoryLabel(this_ptr)) {
            if (o_UILabel_set_text) o_UILabel_set_text(this_ptr, value, method);
            return;
        }

        Il2CppString* curText = nullptr;
        TryReadLabelFields(this_ptr, &curText, nullptr, nullptr);
        if (curText && value && AreIl2CppStringsEqual(curText, value)) {
            return; // Identical text, skip re-evaluating to prevent flicker
        }

        if (value && value->length > 0) {
            Il2CppString* newText = EvaluateLabelText(this_ptr, value, true);
            if (newText) {
                value = newText;
            }
        }

        if (curText && value && AreIl2CppStringsEqual(curText, value)) {
            return; // Identical after translation, skip redundant NGUI geometry clear
        }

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
        if (curText && value && AreIl2CppStringsEqual(curText, value)) {
            return; // Identical text, skip re-evaluating to prevent flicker
        }

        if (value && value->length > 0) {
            Il2CppString* newText = EvaluateLabelText(this_ptr, value, true);
            if (newText) {
                value = newText;
            }
        }

        if (curText && value && AreIl2CppStringsEqual(curText, value)) {
            return; // Identical after translation, skip redundant NGUI geometry clear
        }

        if (o_CustomUILabel_set_text) {
            o_CustomUILabel_set_text(this_ptr, value, method);
        }
    }

    static void Hook_UIText_set_text(Il2CppObject* this_ptr, Il2CppString* value, void* method) {
        if (this_ptr && value && value->length > 0) {
            std::string original = Il2CppUtils::Il2CppStringToUtf8(value);
            if (!original.empty() && Il2CppUtils::ContainsJapanese(original)) {
                std::string path = ComputeHierarchyPath(this_ptr);
                std::string translated;
                if (Config::Current.enable_ui_translation &&
                    ((!path.empty() && Translation::TranslateUIPath(path, original, translated)) ||
                     Translation::TranslateText(original, translated))) {
                    if (translated != original) {
                        Il2CppString* trStr = Il2CppUtils::Utf8ToIl2CppString(translated);
                        if (trStr) value = trStr;
                    }
                } else if (Config::Current.dump_missing_strings &&
                           !path.empty() &&
                           Translation::GetActiveStoryId() == 0 &&
                           !Translation::IsKnownDynamicString(original)) {
                    Translation::DumpUIPath(path, original);
                }
            }
        }

        if (o_UIText_set_text) {
            o_UIText_set_text(this_ptr, value, method);
        }
    }

    static Il2CppString* Hook_ConstText_Name(int32_t textId, void* method) {
        Il2CppString* origResult = o_ConstText_Name ? o_ConstText_Name(textId, method) : nullptr;
        std::string origUtf8;
        if (origResult && origResult->length > 0) {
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
            if (Translation::TranslateConstText(textId, translated)) {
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

    static Il2CppString* Hook_ConstText_Format(int32_t textId, void* args, void* method) {
        Il2CppString* res = o_ConstText_Format ? o_ConstText_Format(textId, args, method) : nullptr;
        if (res && res->length > 0) {
            std::string formatted = Il2CppUtils::Il2CppStringToUtf8(res);
            if (!formatted.empty() && Il2CppUtils::ContainsJapanese(formatted)) {
                Translation::MarkKnownDynamicString(formatted);
            }
        }
        return res;
    }

    static void Hook_PartsEquipmentDetail_setInfoStatusAndUI(Il2CppObject* this_ptr, void* method) {
        if (!this_ptr) {
            if (o_PartsEquipmentDetail_setInfoStatusAndUI) o_PartsEquipmentDetail_setInfoStatusAndUI(this_ptr, method);
            return;
        }

        Il2CppObject* alertTable = *(Il2CppObject**)((uintptr_t)this_ptr + 0x80);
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
            Il2CppObject* alertTable = *(Il2CppObject**)((uintptr_t)t_currentPartsEquipmentDetail + 0x80);
            if (self == alertTable && t_alertTableWasActive) {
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
            Il2CppObject* alertTable = *(Il2CppObject**)((uintptr_t)t_currentPartsEquipmentDetail + 0x80);
            Il2CppObject* alertGo = SafeGetGameObject(alertTable);
            if (self == alertGo && t_alertTableWasActive) {
                // Defer deactivation!
                return;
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
        // Skipping MarkAsChanged() prevents redundant draw call / mesh clears!
        if (!args && str) {
            Il2CppString* curText = nullptr;
            TryReadLabelFields(this_ptr, &curText, nullptr, nullptr);
            if (curText && AreIl2CppStringsEqual(curText, str)) {
                *(bool*)((uintptr_t)this_ptr + 0x298) = true; // isInit = true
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

        FontManager::Init();
        TextSettingManager::Init();

        // Resolve UILabel setters and methods
        s_UILabel_set_fontSize = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_fontSize", 1);
        s_UILabel_set_overflowMethod = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_overflowMethod", 1);
        s_UILabel_set_alignment = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_alignment", 1);
        s_UILabel_set_maxLineCount = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_maxLineCount", 1);
        s_UILabel_set_spacingX = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_spacingX", 1);
        s_UILabel_set_spacingY = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_spacingY", 1);
        s_UILabel_set_overflowEllipsis = (SetBoolFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_overflowEllipsis", 1);
        s_UILabel_set_trueTypeFont = (SetObjectFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_trueTypeFont", 1);
        s_UILabel_set_bitmapFont = (SetObjectFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "set_bitmapFont", 1);
        s_UILabel_MarkAsChanged = (VoidMethodFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UILabel", "MarkAsChanged", 0);

        // Resolve UIWidget width/height
        s_UIWidget_set_width = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "set_width", 1);
        s_UIWidget_set_height = (SetIntFn)Il2CppUtils::GetMethodAddr("Assembly-CSharp.dll", "", "UIWidget", "set_height", 1);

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
                if (pPtr) {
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
