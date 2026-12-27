LOCAL_PATH := $(call my-dir)/..

# Prebuilt Dobby Hook library
include $(CLEAR_VARS)
LOCAL_MODULE := dobby
LOCAL_SRC_FILES := src/hook/dobby/lib/$(TARGET_ARCH_ABI)/libdobby.a
LOCAL_EXPORT_C_INCLUDES := $(LOCAL_PATH)/src/hook/dobby/include
include $(PREBUILT_STATIC_LIBRARY)

# DaringTact Translation Shared Library
include $(CLEAR_VARS)
LOCAL_MODULE := daringtact

LOCAL_C_INCLUDES := \
    $(LOCAL_PATH)/include \
    $(LOCAL_PATH)/src \
    $(LOCAL_PATH)/src/plugin \
    $(LOCAL_PATH)/src/hook \
    $(LOCAL_PATH)/src/hook/dobby/include \
    $(LOCAL_PATH)/src/il2cpp \
    $(LOCAL_PATH)/src/hooks \
    $(LOCAL_PATH)/src/translation \
    $(LOCAL_PATH)/src/gui \
    $(LOCAL_PATH)/src/updater

LOCAL_SRC_FILES := \
    src/main.cpp \
    src/config.cpp \
    src/hook/detour.cpp \
    src/il2cpp/il2cpp_api.cpp \
    src/il2cpp/il2cpp_utils.cpp \
    src/hooks/ui_hook.cpp \
    src/hooks/story_hook.cpp \
    src/hooks/graphics_hook.cpp \
    src/hooks/db_hook.cpp \
    src/hooks/texture_hook.cpp \
    src/hooks/bundle_hook.cpp \
    src/translation/translation_mgr.cpp \
    src/translation/texture_mgr.cpp \
    src/translation/font_mgr.cpp \
    src/translation/text_setting_mgr.cpp \
    src/translation/bundle_mgr.cpp \
    src/gui/android_gui.cpp \
    src/plugin/plugin_mgr.cpp \
    src/updater/ota_updater.cpp

LOCAL_CPPFLAGS := -std=c++17 -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden
LOCAL_LDFLAGS += -Wl,-z,max-page-size=16384
LOCAL_STATIC_LIBRARIES := dobby
LOCAL_LDLIBS := -llog -ldl -lz -landroid

include $(BUILD_SHARED_LIBRARY)
