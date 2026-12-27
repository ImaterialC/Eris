#include "android_gui.h"

#ifdef __ANDROID__
#include "config.h"
#include "logger.h"
#include "hooks/ui_hook.h"
#include "hooks/graphics_hook.h"
#include "translation/translation_mgr.h"
#include "translation/text_setting_mgr.h"
#include "translation/font_mgr.h"
#include "translation/texture_mgr.h"
#include "updater/ota_updater.h"
#include "plugin/plugin_mgr.h"

#include <android/looper.h>
#include <sys/timerfd.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace AndroidGUI {

    // ------------------------------------------------------------------------
    // State & Dispatch
    // ------------------------------------------------------------------------
    static std::atomic<bool> s_initialized{ false };
    static std::atomic<bool> s_menuVisible{ false };
    static std::atomic<bool> s_requestToggle{ false };
    static std::atomic<bool> s_requestBadgeUpdate{ false };
    static std::atomic<bool> s_requestStatusRefresh{ false };

    static int s_mainEventFd = -1;
    static int s_activeTimerFd = -1;
    static ALooper* s_mainLooper = nullptr;

    // Global JNI references strictly created and accessed on Main UI Thread
    static jobject s_dialog = nullptr;
    static jobject s_floatingBadge = nullptr;
    static jobject s_titleTv = nullptr;
    static jobject s_statusBadgeTv = nullptr;
    static jobject s_statsSummaryTv = nullptr;

    // Header buttons
    static jobject s_btnCloseMenu = nullptr;

    // Tab buttons & containers
    static jobject s_tabBtnTranslations = nullptr;
    static jobject s_tabBtnDisplay = nullptr;
    static jobject s_tabBtnDev = nullptr;
    static jobject s_tabBtnTranslationDebug = nullptr;
    static jobject s_tabLayoutTranslations = nullptr;
    static jobject s_tabLayoutDisplay = nullptr;
    static jobject s_tabLayoutDev = nullptr;
    static jobject s_tabLayoutTranslationDebug = nullptr;
    static int s_activeTab = 0;

    // Tab 1: Translations & Sync
    static jobject s_chkMasterTranslations = nullptr;
    static bool s_lastMaster = false;
    static jobject s_tvPriconneTlSha = nullptr;
    static jobject s_pbPriconneTl = nullptr;
    static jobject s_tvPriconneTlStatus = nullptr;
    static jobject s_btnPriconneTlSync = nullptr;
    static jobject s_btnReloadLocalFiles = nullptr;

    // Tab 2: Display & FPS
    static jobject s_btnFps30 = nullptr;
    static jobject s_btnFps60 = nullptr;
    static jobject s_btnFps120 = nullptr;
    static jobject s_seekFps = nullptr;
    static jobject s_tvFpsLabel = nullptr;
    static jobject s_chkShowFloatingBadge = nullptr;

    // Tab 3: Diagnostics
    static jobject s_tvPatchStatus = nullptr;
    static jobject s_chkEnableTranslationDebug = nullptr;
    static jobject s_chkVerboseDebugLogging = nullptr;
    static jobject s_tvLogPathSummary = nullptr;
    static jobject s_btnFlushUntranslatedDumps = nullptr;
    static std::atomic<bool> s_verboseDebugLogging{ false };

    // Tab 4 (Hidden): Translation Debug
    static jobject s_chkUiStrings = nullptr;
    static jobject s_chkMasterDb = nullptr;
    static jobject s_chkStoryDialogue = nullptr;
    static jobject s_chkUiAtlases = nullptr;
    static jobject s_chkTextSettings = nullptr;
    static jobject s_chkAutoFitOverflow = nullptr;
    static jobject s_chkCustomFont = nullptr;
    static jobject s_chkBundleRedirection = nullptr;
    static jobject s_chkDumpMissingStrings = nullptr;
    static jobject s_chkDumpTextures = nullptr;
    static jobject s_btnFontPreset80 = nullptr;
    static jobject s_btnFontPreset90 = nullptr;
    static jobject s_btnFontPreset100 = nullptr;
    static jobject s_seekFontScale = nullptr;
    static jobject s_tvFontScaleLabel = nullptr;
    static jobject s_btnScanActiveUiPaths = nullptr;
    static jobject s_tvActiveUiPaths = nullptr;
    static jobject s_chkTextDebugCapture = nullptr;
    static jobject s_btnTextDebugRefresh = nullptr;
    static jobject s_btnTextDebugClear = nullptr;
    static jobject s_tvTextDebugPreview = nullptr;

    // Forward declarations
    static int OnMainLooperEvent(int fd, int events, void* data);
    static int OnActiveTimerEvent(int fd, int events, void* data);
    static void BuildDialogIfNeeded(JNIEnv* env, jobject activity);
    static void EnsureFloatingBadge(JNIEnv* env, jobject activity);
    static void SwitchToTab(JNIEnv* env, int tabIdx);
    static void SyncControlsFromConfig(JNIEnv* env);
    static void RefreshTranslationsSummary(JNIEnv* env);
    static void RefreshOtaViewStatus(JNIEnv* env);
    static void PollDialogInteractions(JNIEnv* env, jobject activity);
    static void DisarmActiveTimer();
    static void ArmActiveTimer();
    static void ArmIdleBadgeTimer();
    static void ToggleInGameMenu();

    // ------------------------------------------------------------------------
    // JNI Helpers
    // ------------------------------------------------------------------------
    static bool CheckAndLogJniException(JNIEnv* env, const char* where) {
        if (!env || !env->ExceptionCheck()) return false;
        jthrowable ex = env->ExceptionOccurred();
        env->ExceptionClear();
        if (ex) {
            jclass objCls = env->FindClass("java/lang/Object");
            jmethodID toStrMid = env->GetMethodID(objCls, "toString", "()Ljava/lang/String;");
            jstring jmsg = (jstring)env->CallObjectMethod(ex, toStrMid);
            if (!env->ExceptionCheck() && jmsg) {
                const char* utf = env->GetStringUTFChars(jmsg, nullptr);
                if (utf) {
                    char buf[512];
                    snprintf(buf, sizeof(buf), "[AndroidGUI] JNI exception in %s: %s", where, utf);
                    Logger::Log(buf);
                    env->ReleaseStringUTFChars(jmsg, utf);
                }
                env->DeleteLocalRef(jmsg);
            } else {
                env->ExceptionClear();
            }
            env->DeleteLocalRef(ex);
            env->DeleteLocalRef(objCls);
        }
        return true;
    }

    static bool IsCurrentThreadMain(JNIEnv* env) {
        if (!env) return false;
        jclass looperCls = env->FindClass("android/os/Looper");
        if (!looperCls) return false;
        jmethodID getMainMid = env->GetStaticMethodID(looperCls, "getMainLooper", "()Landroid/os/Looper;");
        jmethodID getMyMid = env->GetStaticMethodID(looperCls, "myLooper", "()Landroid/os/Looper;");
        if (!getMainMid || !getMyMid) {
            env->DeleteLocalRef(looperCls);
            return false;
        }
        jobject mainLooper = env->CallStaticObjectMethod(looperCls, getMainMid);
        jobject myLooper = env->CallStaticObjectMethod(looperCls, getMyMid);
        bool isMain = (mainLooper != nullptr && myLooper != nullptr && env->IsSameObject(mainLooper, myLooper));
        if (mainLooper) env->DeleteLocalRef(mainLooper);
        if (myLooper) env->DeleteLocalRef(myLooper);
        env->DeleteLocalRef(looperCls);
        return isMain;
    }

    static ALooper* GetMainALooper(JNIEnv* env) {
        if (!env) return nullptr;
        jclass looperCls = env->FindClass("android/os/Looper");
        if (!looperCls) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            return nullptr;
        }
        jmethodID getMainMid = env->GetStaticMethodID(looperCls, "getMainLooper", "()Landroid/os/Looper;");
        if (!getMainMid) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(looperCls);
            return nullptr;
        }
        jobject mainLooperObj = env->CallStaticObjectMethod(looperCls, getMainMid);
        env->DeleteLocalRef(looperCls);
        if (!mainLooperObj) return nullptr;

        jclass mainLooperCls = env->GetObjectClass(mainLooperObj);
        jmethodID getQueueMid = env->GetMethodID(mainLooperCls, "getQueue", "()Landroid/os/MessageQueue;");
        if (!getQueueMid) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(mainLooperCls);
            env->DeleteLocalRef(mainLooperObj);
            return nullptr;
        }
        jobject queueObj = env->CallObjectMethod(mainLooperObj, getQueueMid);
        env->DeleteLocalRef(mainLooperCls);
        env->DeleteLocalRef(mainLooperObj);
        if (!queueObj) return nullptr;

        jclass queueCls = env->GetObjectClass(queueObj);
        jfieldID mPtrFid = env->GetFieldID(queueCls, "mPtr", "J");
        if (!mPtrFid) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(queueCls);
            env->DeleteLocalRef(queueObj);
            return nullptr;
        }
        jlong mPtr = env->GetLongField(queueObj, mPtrFid);
        env->DeleteLocalRef(queueCls);
        env->DeleteLocalRef(queueObj);

        if (mPtr == 0) return nullptr;
        // NativeMessageQueue: [ptr + 0] is vptr, [ptr + 8] is sp<Looper> (raw Looper* == ALooper*)
        ALooper* aLooper = *(ALooper**)((uintptr_t)mPtr + 8);
        return aLooper;
    }

    static jobject GetCurrentActivity(JNIEnv* env) {
        jclass atCls = env->FindClass("android/app/ActivityThread");
        if (CheckAndLogJniException(env, "FindClass ActivityThread") || !atCls) {
            return nullptr;
        }

        jmethodID curAppMid = env->GetStaticMethodID(atCls, "currentApplication", "()Landroid/app/Application;");
        if (!env->ExceptionCheck() && curAppMid) {
            jobject app = env->CallStaticObjectMethod(atCls, curAppMid);
            if (!env->ExceptionCheck() && app) {
                jclass ctxCls = env->FindClass("android/content/Context");
                jmethodID getClMid = env->GetMethodID(ctxCls, "getClassLoader", "()Ljava/lang/ClassLoader;");
                jobject classLoader = env->CallObjectMethod(app, getClMid);
                if (!env->ExceptionCheck() && classLoader) {
                    jclass clCls = env->FindClass("java/lang/ClassLoader");
                    jmethodID loadClassMid = env->GetMethodID(clCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
                    jstring jclsName = env->NewStringUTF("com.unity3d.player.UnityPlayer");
                    jclass unityPlayerCls = (jclass)env->CallObjectMethod(classLoader, loadClassMid, jclsName);
                    env->DeleteLocalRef(jclsName);
                    if (!env->ExceptionCheck() && unityPlayerCls) {
                        jfieldID fid = env->GetStaticFieldID(unityPlayerCls, "currentActivity", "Landroid/app/Activity;");
                        if (!env->ExceptionCheck() && fid) {
                            jobject act = env->GetStaticObjectField(unityPlayerCls, fid);
                            if (!env->ExceptionCheck() && act) {
                                return act;
                            }
                        }
                    }
                    env->ExceptionClear();
                }
            }
            env->ExceptionClear();
        } else {
            env->ExceptionClear();
        }

        // Fallback: search ActivityThread.mActivities
        jmethodID curAtMid = env->GetStaticMethodID(atCls, "currentActivityThread", "()Landroid/app/ActivityThread;");
        if (!env->ExceptionCheck() && curAtMid) {
            jobject actThread = env->CallStaticObjectMethod(atCls, curAtMid);
            if (!env->ExceptionCheck() && actThread) {
                jfieldID mActsFid = env->GetFieldID(atCls, "mActivities", "Landroid/util/ArrayMap;");
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    mActsFid = env->GetFieldID(atCls, "mActivities", "Ljava/util/Map;");
                }
                if (!env->ExceptionCheck() && mActsFid) {
                    jobject mapObj = env->GetObjectField(actThread, mActsFid);
                    if (!env->ExceptionCheck() && mapObj) {
                        jclass mapCls = env->FindClass("java/util/Map");
                        jmethodID valuesMid = env->GetMethodID(mapCls, "values", "()Ljava/util/Collection;");
                        jobject valuesColl = env->CallObjectMethod(mapObj, valuesMid);
                        if (!env->ExceptionCheck() && valuesColl) {
                            jclass collCls = env->FindClass("java/util/Collection");
                            jmethodID toArrMid = env->GetMethodID(collCls, "toArray", "()[Ljava/lang/Object;");
                            jobjectArray records = (jobjectArray)env->CallObjectMethod(valuesColl, toArrMid);
                            if (!env->ExceptionCheck() && records) {
                                jsize count = env->GetArrayLength(records);
                                for (jsize i = 0; i < count; ++i) {
                                    jobject rec = env->GetObjectArrayElement(records, i);
                                    if (rec) {
                                        jclass recCls = env->GetObjectClass(rec);
                                        jfieldID actFid = env->GetFieldID(recCls, "activity", "Landroid/app/Activity;");
                                        if (!env->ExceptionCheck() && actFid) {
                                            jobject act = env->GetObjectField(rec, actFid);
                                            if (!env->ExceptionCheck() && act) {
                                                return act;
                                            }
                                        }
                                        env->ExceptionClear();
                                        env->DeleteLocalRef(rec);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        env->ExceptionClear();
        return nullptr;
    }

    static float GetDisplayDensity(JNIEnv* env, jobject context) {
        float density = 2.0f;
        if (!context) return density;
        jclass ctxCls = env->FindClass("android/content/Context");
        jmethodID getResMid = env->GetMethodID(ctxCls, "getResources", "()Landroid/content/res/Resources;");
        jobject res = env->CallObjectMethod(context, getResMid);
        if (res) {
            jclass resCls = env->FindClass("android/content/res/Resources");
            jmethodID getDmMid = env->GetMethodID(resCls, "getDisplayMetrics", "()Landroid/util/DisplayMetrics;");
            jobject dm = env->CallObjectMethod(res, getDmMid);
            if (dm) {
                jclass dmCls = env->FindClass("android/util/DisplayMetrics");
                jfieldID densityFid = env->GetFieldID(dmCls, "density", "F");
                density = env->GetFloatField(dm, densityFid);
                env->DeleteLocalRef(dm);
                env->DeleteLocalRef(dmCls);
            }
            env->DeleteLocalRef(res);
            env->DeleteLocalRef(resCls);
        }
        if (density < 1.0f) density = 1.0f;
        return density;
    }

    static void SetTextViewText(JNIEnv* env, jobject tv, const std::string& text) {
        if (!tv) return;
        jclass tvCls = env->FindClass("android/widget/TextView");
        jmethodID setTextMid = env->GetMethodID(tvCls, "setText", "(Ljava/lang/CharSequence;)V");
        jstring jstr = env->NewStringUTF(text.c_str());
        env->CallVoidMethod(tv, setTextMid, jstr);
        env->DeleteLocalRef(jstr);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static bool GetCompoundButtonChecked(JNIEnv* env, jobject btn) {
        if (!btn) return false;
        jclass cls = env->FindClass("android/widget/CompoundButton");
        jmethodID mid = env->GetMethodID(cls, "isChecked", "()Z");
        jboolean res = env->CallBooleanMethod(btn, mid);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return false;
        }
        return res == JNI_TRUE;
    }

    static void SetCompoundButtonChecked(JNIEnv* env, jobject btn, bool checked) {
        if (!btn) return;
        jclass cls = env->FindClass("android/widget/CompoundButton");
        jmethodID mid = env->GetMethodID(cls, "setChecked", "(Z)V");
        env->CallVoidMethod(btn, mid, checked ? JNI_TRUE : JNI_FALSE);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static bool ConsumeToggleAction(JNIEnv* env, jobject toggleBtn) {
        if (!toggleBtn) return false;
        if (GetCompoundButtonChecked(env, toggleBtn)) {
            SetCompoundButtonChecked(env, toggleBtn, false);
            return true;
        }
        return false;
    }

    static int GetSeekBarProgress(JNIEnv* env, jobject seekBar) {
        if (!seekBar) return 0;
        jclass cls = env->FindClass("android/widget/ProgressBar");
        jmethodID mid = env->GetMethodID(cls, "getProgress", "()I");
        jint val = env->CallIntMethod(seekBar, mid);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return 0;
        }
        return (int)val;
    }

    static void SetSeekBarProgress(JNIEnv* env, jobject seekBar, int val) {
        if (!seekBar) return;
        jclass cls = env->FindClass("android/widget/ProgressBar");
        jmethodID mid = env->GetMethodID(cls, "setProgress", "(I)V");
        env->CallVoidMethod(seekBar, mid, (jint)val);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static void SetViewVisibility(JNIEnv* env, jobject view, int visibility) {
        if (!view) return;
        jclass cls = env->FindClass("android/view/View");
        jmethodID mid = env->GetMethodID(cls, "setVisibility", "(I)V");
        env->CallVoidMethod(view, mid, (jint)visibility);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static void SetViewBgColor(JNIEnv* env, jobject view, jint argbColor, jfloat cornerRadiusPx = 16.0f, jint strokeColor = 0, jint strokeWidthPx = 0) {
        if (!view) return;
        jclass gdCls = env->FindClass("android/graphics/drawable/GradientDrawable");
        jmethodID gdCtor = env->GetMethodID(gdCls, "<init>", "()V");
        jmethodID setColorMid = env->GetMethodID(gdCls, "setColor", "(I)V");
        jmethodID setRadiusMid = env->GetMethodID(gdCls, "setCornerRadius", "(F)V");
        jmethodID setStrokeMid = env->GetMethodID(gdCls, "setStroke", "(II)V");
        jclass viewCls = env->FindClass("android/view/View");
        jmethodID setBgMid = env->GetMethodID(viewCls, "setBackground", "(Landroid/graphics/drawable/Drawable;)V");

        jobject gd = env->NewObject(gdCls, gdCtor);
        if (gd) {
            env->CallVoidMethod(gd, setColorMid, argbColor);
            env->CallVoidMethod(gd, setRadiusMid, cornerRadiusPx);
            if (strokeWidthPx > 0) {
                env->CallVoidMethod(gd, setStrokeMid, strokeWidthPx, strokeColor);
            }
            env->CallVoidMethod(view, setBgMid, gd);
            env->DeleteLocalRef(gd);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static void AddViewWithMargins(JNIEnv* env, jobject parentLayout, jobject childView, int bottomMarginPx = 10, int weight = 0, int width = -1) {
        if (!parentLayout || !childView) return;
        jclass vgCls = env->FindClass("android/view/ViewGroup");
        jclass lpCls = env->FindClass("android/widget/LinearLayout$LayoutParams");
        jmethodID lpCtor = env->GetMethodID(lpCls, "<init>", "(IIF)V");
        jmethodID setMarginsMid = env->GetMethodID(lpCls, "setMargins", "(IIII)V");
        jmethodID addViewMid = env->GetMethodID(vgCls, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");

        jint widthSpec = (weight > 0) ? 0 : width;
        jobject lp = env->NewObject(lpCls, lpCtor, widthSpec, (jint)-2 /*WRAP_CONTENT*/, (jfloat)weight);
        env->CallVoidMethod(lp, setMarginsMid, 4, 3, 4, bottomMarginPx);
        env->CallVoidMethod(parentLayout, addViewMid, childView, lp);
        env->DeleteLocalRef(lp);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    static jobject CreateLabelTextView(JNIEnv* env, jobject context, const std::string& text, float textSizeSp, jint textColor, bool bold = false) {
        jclass tvCls = env->FindClass("android/widget/TextView");
        jmethodID ctor = env->GetMethodID(tvCls, "<init>", "(Landroid/content/Context;)V");
        jmethodID setTextSizeMid = env->GetMethodID(tvCls, "setTextSize", "(F)V");
        jmethodID setTextColorMid = env->GetMethodID(tvCls, "setTextColor", "(I)V");
        jmethodID setPadMid = env->GetMethodID(tvCls, "setPadding", "(IIII)V");

        jobject tv = env->NewObject(tvCls, ctor, context);
        SetTextViewText(env, tv, text);
        env->CallVoidMethod(tv, setTextSizeMid, (jfloat)textSizeSp);
        env->CallVoidMethod(tv, setTextColorMid, textColor);
        env->CallVoidMethod(tv, setPadMid, 8, 4, 8, 4);
        if (bold) {
            jclass tfCls = env->FindClass("android/graphics/Typeface");
            jfieldID defaultBoldFid = env->GetStaticFieldID(tfCls, "DEFAULT_BOLD", "Landroid/graphics/Typeface;");
            jobject boldTf = env->GetStaticObjectField(tfCls, defaultBoldFid);
            jmethodID setTfMid = env->GetMethodID(tvCls, "setTypeface", "(Landroid/graphics/Typeface;)V");
            env->CallVoidMethod(tv, setTfMid, boldTf);
            env->DeleteLocalRef(boldTf);
        }
        return env->NewGlobalRef(tv);
    }

    static jobject CreateCheckBox(JNIEnv* env, jobject context, const std::string& label, bool initialChecked) {
        jclass cbCls = env->FindClass("android/widget/CheckBox");
        jmethodID ctor = env->GetMethodID(cbCls, "<init>", "(Landroid/content/Context;)V");
        jmethodID setTextSizeMid = env->GetMethodID(cbCls, "setTextSize", "(F)V");
        jmethodID setTextColorMid = env->GetMethodID(cbCls, "setTextColor", "(I)V");
        jmethodID setPadMid = env->GetMethodID(cbCls, "setPadding", "(IIII)V");

        jobject cb = env->NewObject(cbCls, ctor, context);
        SetTextViewText(env, cb, " " + label);
        env->CallVoidMethod(cb, setTextSizeMid, 12.5f);
        env->CallVoidMethod(cb, setTextColorMid, (jint)0xFFF1F5F9);
        env->CallVoidMethod(cb, setPadMid, 10, 8, 10, 8);
        SetCompoundButtonChecked(env, cb, initialChecked);
        return env->NewGlobalRef(cb);
    }

    static jobject CreateActionButton(JNIEnv* env, jobject context, const std::string& label, jint bgColor = 0xFF2563EB, float textSizeSp = 12.0f) {
        jclass tbCls = env->FindClass("android/widget/ToggleButton");
        jmethodID ctor = env->GetMethodID(tbCls, "<init>", "(Landroid/content/Context;)V");
        jmethodID setTextOnMid = env->GetMethodID(tbCls, "setTextOn", "(Ljava/lang/CharSequence;)V");
        jmethodID setTextOffMid = env->GetMethodID(tbCls, "setTextOff", "(Ljava/lang/CharSequence;)V");
        jmethodID setAllCapsMid = env->GetMethodID(tbCls, "setAllCaps", "(Z)V");
        jmethodID setTextSizeMid = env->GetMethodID(tbCls, "setTextSize", "(F)V");
        jmethodID setTextColorMid = env->GetMethodID(tbCls, "setTextColor", "(I)V");
        jmethodID setPadMid = env->GetMethodID(tbCls, "setPadding", "(IIII)V");

        jobject tb = env->NewObject(tbCls, ctor, context);
        jstring jstr = env->NewStringUTF(label.c_str());
        env->CallVoidMethod(tb, setTextOnMid, jstr);
        env->CallVoidMethod(tb, setTextOffMid, jstr);
        env->DeleteLocalRef(jstr);
        SetTextViewText(env, tb, label);
        env->CallVoidMethod(tb, setAllCapsMid, JNI_FALSE);
        env->CallVoidMethod(tb, setTextSizeMid, textSizeSp);
        env->CallVoidMethod(tb, setTextColorMid, (jint)0xFFFFFFFF);
        env->CallVoidMethod(tb, setPadMid, 14, 10, 14, 10);
        SetCompoundButtonChecked(env, tb, false);
        SetViewBgColor(env, tb, bgColor, 12.0f);
        return env->NewGlobalRef(tb);
    }

    static void UpdateTab2PresetHighlights(JNIEnv* env, int fps, int fontScalePct) {
        const jint activeBg = (jint)0xFF2563EB;
        const jint inactiveBg = (jint)0xFF334155;
        SetViewBgColor(env, s_btnFps30,  (fps == 30)  ? activeBg : inactiveBg, 12.0f);
        SetViewBgColor(env, s_btnFps60,  (fps == 60)  ? activeBg : inactiveBg, 12.0f);
        SetViewBgColor(env, s_btnFps120, (fps == 120) ? activeBg : inactiveBg, 12.0f);

        SetViewBgColor(env, s_btnFontPreset80,  (fontScalePct == 80)  ? activeBg : inactiveBg, 12.0f);
        SetViewBgColor(env, s_btnFontPreset90,  (fontScalePct == 90)  ? activeBg : inactiveBg, 12.0f);
        SetViewBgColor(env, s_btnFontPreset100, (fontScalePct == 100) ? activeBg : inactiveBg, 12.0f);
    }

    // ------------------------------------------------------------------------
    // Floating 'DT' Edge Badge View (Requirement R2)
    // ------------------------------------------------------------------------
    static void EnsureFloatingBadge(JNIEnv* env, jobject activity) {
        if (s_floatingBadge || !activity) return;

        float density = GetDisplayDensity(env, activity);
        int badgeWidthPx = (int)(36.0f * density + 0.5f);
        int badgeHeightPx = (int)(24.0f * density + 0.5f);

        jclass actCls = env->GetObjectClass(activity);
        jmethodID getWinMid = env->GetMethodID(actCls, "getWindow", "()Landroid/view/Window;");
        jobject window = env->CallObjectMethod(activity, getWinMid);
        if (!window) return;

        jclass winCls = env->FindClass("android/view/Window");
        jmethodID getDecorMid = env->GetMethodID(winCls, "getDecorView", "()Landroid/view/View;");
        jobject decorView = env->CallObjectMethod(window, getDecorMid);
        env->DeleteLocalRef(window);
        if (!decorView) return;

        // Create Badge as a ToggleButton so tap events natively toggle on Main UI Thread
        jobject badge = CreateActionButton(env, activity, "DT", 0xCC1E293B, 11.0f);
        if (!badge) {
            env->DeleteLocalRef(decorView);
            return;
        }

        // Apply dark pill styling: #161922 semi-transparent, #2A3142 border, pill radius
        SetViewBgColor(env, badge, (jint)0xCC161922, badgeHeightPx / 2.0f, (jint)0xFF2A3142, (jint)(1.5f * density));

        // Non-focusable overlay view per Requirement R2 so it never steals focus or blocks back navigation
        jclass viewCls = env->FindClass("android/view/View");
        jmethodID setFocusableMid = env->GetMethodID(viewCls, "setFocusable", "(Z)V");
        jmethodID setFocusableInTouchMid = env->GetMethodID(viewCls, "setFocusableInTouchMode", "(Z)V");
        jmethodID setClickableMid = env->GetMethodID(viewCls, "setClickable", "(Z)V");
        jmethodID setElevationMid = env->GetMethodID(viewCls, "setElevation", "(F)V");

        env->CallVoidMethod(badge, setFocusableMid, JNI_FALSE);
        env->CallVoidMethod(badge, setFocusableInTouchMid, JNI_FALSE);
        env->CallVoidMethod(badge, setClickableMid, JNI_TRUE);
        if (setElevationMid) {
            env->CallVoidMethod(badge, setElevationMid, 120.0f);
        }

        // Anchor at top-right / top-center edge using FrameLayout.LayoutParams
        jclass lpCls = env->FindClass("android/widget/FrameLayout$LayoutParams");
        jmethodID lpCtor = env->GetMethodID(lpCls, "<init>", "(III)V");
        jmethodID setMarginsMid = env->GetMethodID(lpCls, "setMargins", "(IIII)V");

        // Gravity: TOP (0x30) | END (0x05) = 0x35
        jobject lp = env->NewObject(lpCls, lpCtor, (jint)badgeWidthPx, (jint)badgeHeightPx, (jint)0x35);
        int topMargin = (int)(8.0f * density + 0.5f);
        int rightMargin = (int)(16.0f * density + 0.5f);
        env->CallVoidMethod(lp, setMarginsMid, 0, (jint)topMargin, (jint)rightMargin, 0);

        jclass vgCls = env->FindClass("android/view/ViewGroup");
        jmethodID addViewMid = env->GetMethodID(vgCls, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");
        env->CallVoidMethod(decorView, addViewMid, badge, lp);
        if (CheckAndLogJniException(env, "decorView.addView badge")) {
            env->DeleteLocalRef(lp);
            env->DeleteLocalRef(decorView);
            env->DeleteLocalRef(badge);
            return;
        }

        env->DeleteLocalRef(lp);
        env->DeleteLocalRef(decorView);

        s_floatingBadge = badge;

        // Respect Config::Get().show_floating_badge
        bool showBadge = Config::Current.show_floating_badge.load();
        SetViewVisibility(env, s_floatingBadge, showBadge ? 0 /*VISIBLE*/ : 8 /*GONE*/);
        Logger::Log("[AndroidGUI] Floating 'DT' edge badge attached to DecorView!");
    }

    void UpdateFloatingBadgeVisibility() {
        s_requestBadgeUpdate.store(true);
        if (s_mainEventFd >= 0) {
            uint64_t val = 1;
            write(s_mainEventFd, &val, sizeof(val));
        }
        if (s_mainLooper) {
            ALooper_wake(s_mainLooper);
        }
    }

    void RefreshGuiStatus() {
        s_requestStatusRefresh.store(true);
        if (s_mainEventFd >= 0) {
            uint64_t val = 1;
            write(s_mainEventFd, &val, sizeof(val));
        }
        if (s_mainLooper) {
            ALooper_wake(s_mainLooper);
        }
    }

    // ------------------------------------------------------------------------
    // Build Compact 3-Tab Dialog Card (Requirement R1)
    // ------------------------------------------------------------------------
    static void BuildDialogIfNeeded(JNIEnv* env, jobject activity) {
        if (s_dialog || !activity) return;

        float density = GetDisplayDensity(env, activity);

        jclass dialogCls = env->FindClass("android/app/Dialog");
        jclass scrollCls = env->FindClass("android/widget/ScrollView");
        jclass linearCls = env->FindClass("android/widget/LinearLayout");
        jclass windowCls = env->FindClass("android/view/Window");
        jclass pbCls = env->FindClass("android/widget/ProgressBar");

        jmethodID dialogCtor = env->GetMethodID(dialogCls, "<init>", "(Landroid/content/Context;I)V");
        jmethodID setContentViewMid = env->GetMethodID(dialogCls, "setContentView", "(Landroid/view/View;)V");
        jmethodID getWindowMid = env->GetMethodID(dialogCls, "getWindow", "()Landroid/view/Window;");
        jmethodID setLayoutMid = env->GetMethodID(windowCls, "setLayout", "(II)V");

        jmethodID scrollCtor = env->GetMethodID(scrollCls, "<init>", "(Landroid/content/Context;)V");
        jmethodID scrollAddViewMid = env->GetMethodID(scrollCls, "addView", "(Landroid/view/View;)V");

        jmethodID linearCtor = env->GetMethodID(linearCls, "<init>", "(Landroid/content/Context;)V");
        jmethodID setOrientMid = env->GetMethodID(linearCls, "setOrientation", "(I)V");
        jmethodID setPadMid = env->GetMethodID(linearCls, "setPadding", "(IIII)V");

        // Theme_DeviceDefault_Dialog_NoActionBar = 0x01030129
        jobject dlg = env->NewObject(dialogCls, dialogCtor, activity, (jint)0x01030129);
        if (CheckAndLogJniException(env, "Dialog.<init>") || !dlg) return;
        s_dialog = env->NewGlobalRef(dlg);

        jmethodID setCanceledOnTouchOutsideMid = env->GetMethodID(dialogCls, "setCanceledOnTouchOutside", "(Z)V");
        if (setCanceledOnTouchOutsideMid) {
            env->CallVoidMethod(s_dialog, setCanceledOnTouchOutsideMid, JNI_TRUE);
        }

        // Root ScrollView & Container
        jobject scroll = env->NewObject(scrollCls, scrollCtor, activity);
        // Compact dark card #161922 with #2A3142 border, ~18dp corner radius
        SetViewBgColor(env, scroll, (jint)0xFF161922, 18.0f * density, (jint)0xFF2A3142, (jint)(1.5f * density));

        jobject root = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(root, setOrientMid, 1 /*VERTICAL*/);
        int rootPad = (int)(16.0f * density);
        env->CallVoidMethod(root, setPadMid, rootPad, rootPad, rootPad, rootPad);

        // --------------------------------------------------------------------
        // Header Bar: Title, Version/Status Badge, and [X] Close Button
        // --------------------------------------------------------------------
        jobject headerBar = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(headerBar, setOrientMid, 0 /*HORIZONTAL*/);

        s_titleTv = CreateLabelTextView(env, activity, "DaringTact", 16.0f, (jint)0xFF60A5FA, true);
        s_statusBadgeTv = CreateLabelTextView(env, activity, " v1.3 [paradon] ", 10.5f, (jint)0xFF94A3B8, true);
        SetViewBgColor(env, s_statusBadgeTv, (jint)0xFF1E293B, 8.0f * density, (jint)0xFF334155, (jint)(1.0f * density));

        s_btnCloseMenu = CreateActionButton(env, activity, " [X] ", (jint)0xFFDC2626, 12.0f);

        AddViewWithMargins(env, headerBar, s_titleTv, 4, 0, -2 /*WRAP_CONTENT*/);
        AddViewWithMargins(env, headerBar, s_statusBadgeTv, 4, 0, -2 /*WRAP_CONTENT*/);

        // Spacer to push close button to far right
        jobject headerSpacer = env->NewObject(linearCls, linearCtor, activity);
        AddViewWithMargins(env, headerBar, headerSpacer, 4, 1, 0);
        env->DeleteLocalRef(headerSpacer);

        AddViewWithMargins(env, headerBar, s_btnCloseMenu, 4, 0, -2 /*WRAP_CONTENT*/);
        AddViewWithMargins(env, root, headerBar, (int)(12.0f * density));

        // --------------------------------------------------------------------
        // Tab Navigation Row (3 Main Tabs + 1 Gated Debug Tab)
        // --------------------------------------------------------------------
        jobject tabRow = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tabRow, setOrientMid, 0 /*HORIZONTAL*/);

        s_tabBtnTranslations = CreateActionButton(env, activity, "Translations", (jint)0xFF2563EB, 10.5f);
        s_tabBtnDisplay = CreateActionButton(env, activity, "Display", (jint)0xFF1E293B, 10.5f);
        s_tabBtnDev = CreateActionButton(env, activity, "Diagnostics", (jint)0xFF1E293B, 10.5f);
        s_tabBtnTranslationDebug = CreateActionButton(env, activity, "TL Debug", (jint)0xFF1E293B, 10.5f);
        SetViewVisibility(env, s_tabBtnTranslationDebug, Config::Current.enable_translation_debug.load() ? 0 /*VISIBLE*/ : 8 /*GONE*/);

        AddViewWithMargins(env, tabRow, s_tabBtnTranslations, 6, 1);
        AddViewWithMargins(env, tabRow, s_tabBtnDisplay, 6, 1);
        AddViewWithMargins(env, tabRow, s_tabBtnDev, 6, 1);
        AddViewWithMargins(env, tabRow, s_tabBtnTranslationDebug, 6, 1);
        AddViewWithMargins(env, root, tabRow, (int)(14.0f * density));

        // ====================================================================
        // TAB 1: Translations & Sync
        // ====================================================================
        jobject tab1 = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tab1, setOrientMid, 1 /*VERTICAL*/);
        s_tabLayoutTranslations = env->NewGlobalRef(tab1);

        // Master Enable All Translations toggle
        bool masterEnabled = Config::Current.enable_ui_translation.load() ||
                             Config::Current.enable_master_translation.load() ||
                             Config::Current.enable_story_translation.load();
        s_chkMasterTranslations = CreateCheckBox(env, activity, "Enable All Translations", masterEnabled);
        AddViewWithMargins(env, s_tabLayoutTranslations, s_chkMasterTranslations, 6);

        // Compact loaded counts summary label
        s_statsSummaryTv = CreateLabelTextView(env, activity, "Loaded: ConstText: 0 | UI Paths: 0 | MasterDB: 0 | Stories: 0 | TextSettings: No | Atlas/Tex: 0", 11.0f, (jint)0xFF94A3B8, false);
        AddViewWithMargins(env, s_tabLayoutTranslations, s_statsSummaryTv, 10);

        // Patch & Translation Update Notification Card
        jobject tlSyncCard = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tlSyncCard, setOrientMid, 1 /*VERTICAL*/);
        SetViewBgColor(env, tlSyncCard, (jint)0xFF1E2330, 12.0f * density, (jint)0xFF2A3142, (jint)(1.0f * density));
        env->CallVoidMethod(tlSyncCard, setPadMid, (int)(12.0f * density), (int)(10.0f * density), (int)(12.0f * density), (int)(10.0f * density));

        jobject tlCardTitle = CreateLabelTextView(env, activity, "Native Translation Pack & Patch Status", 12.5f, (jint)0xFF38BDF8, true);
        AddViewWithMargins(env, tlSyncCard, tlCardTitle, 4);

        std::string installedVer = OtaUpdater::GetInstalledVersion();
        s_tvPriconneTlSha = CreateLabelTextView(env, activity, "Installed Version: " + installedVer, 11.0f, (jint)0xFFCBD5E1, false);
        AddViewWithMargins(env, tlSyncCard, s_tvPriconneTlSha, 6);

        // Live progress bar (0..100)
        jmethodID pbCtor = env->GetMethodID(pbCls, "<init>", "(Landroid/content/Context;Landroid/util/AttributeSet;I)V");
        // Style: android.R.attr.progressBarStyleHorizontal = 0x01010078
        jobject pbObj = env->NewObject(pbCls, pbCtor, activity, nullptr, (jint)0x01010078);
        jmethodID setMaxMid = env->GetMethodID(pbCls, "setMax", "(I)V");
        env->CallVoidMethod(pbObj, setMaxMid, 100);
        s_pbPriconneTl = env->NewGlobalRef(pbObj);
        AddViewWithMargins(env, tlSyncCard, s_pbPriconneTl, 6);

        s_tvPriconneTlStatus = CreateLabelTextView(env, activity, "Status: " + OtaUpdater::GetStatusMessage(), 11.0f, (jint)0xFF34D399, false);
        AddViewWithMargins(env, tlSyncCard, s_tvPriconneTlStatus, 8);

        jobject tlBtnRow = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tlBtnRow, setOrientMid, 0 /*HORIZONTAL*/);
        s_btnPriconneTlSync = CreateActionButton(env, activity, "Check for Patch Updates", (jint)0xFF10B981, 11.5f);
        s_btnReloadLocalFiles = CreateActionButton(env, activity, "Reload Local Files", (jint)0xFF334155, 11.5f);
        AddViewWithMargins(env, tlBtnRow, s_btnPriconneTlSync, 4, 1);
        AddViewWithMargins(env, tlBtnRow, s_btnReloadLocalFiles, 4, 1);
        AddViewWithMargins(env, tlSyncCard, tlBtnRow, 4);

        AddViewWithMargins(env, s_tabLayoutTranslations, tlSyncCard, 12);

        AddViewWithMargins(env, root, s_tabLayoutTranslations, 6);

        // ====================================================================
        // TAB 2: Display & FPS
        // ====================================================================
        jobject tab2 = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tab2, setOrientMid, 1 /*VERTICAL*/);
        s_tabLayoutDisplay = env->NewGlobalRef(tab2);

        // FPS selector buttons & seekbar
        char fpsBuf[64];
        snprintf(fpsBuf, sizeof(fpsBuf), "Target FPS: %d FPS (30 - 120)", Config::Current.target_fps.load());
        s_tvFpsLabel = CreateLabelTextView(env, activity, fpsBuf, 12.5f, (jint)0xFFE2E8F0, true);
        AddViewWithMargins(env, s_tabLayoutDisplay, s_tvFpsLabel, 4);

        jobject fpsBtnRow = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(fpsBtnRow, setOrientMid, 0 /*HORIZONTAL*/);
        s_btnFps30 = CreateActionButton(env, activity, "30 FPS", (jint)0xFF334155, 11.5f);
        s_btnFps60 = CreateActionButton(env, activity, "60 FPS", (jint)0xFF334155, 11.5f);
        s_btnFps120 = CreateActionButton(env, activity, "120 FPS", (jint)0xFF334155, 11.5f);
        AddViewWithMargins(env, fpsBtnRow, s_btnFps30, 4, 1);
        AddViewWithMargins(env, fpsBtnRow, s_btnFps60, 4, 1);
        AddViewWithMargins(env, fpsBtnRow, s_btnFps120, 4, 1);
        AddViewWithMargins(env, s_tabLayoutDisplay, fpsBtnRow, 6);

        jclass seekCls = env->FindClass("android/widget/SeekBar");
        jmethodID seekCtor = env->GetMethodID(seekCls, "<init>", "(Landroid/content/Context;)V");
        jobject seekFpsObj = env->NewObject(seekCls, seekCtor, activity);
        env->CallVoidMethod(seekFpsObj, setMaxMid, 90); // 0..90 -> 30..120 FPS
        s_seekFps = env->NewGlobalRef(seekFpsObj);
        int fpsProgress = std::clamp(Config::Current.target_fps.load(), 30, 120) - 30;
        SetSeekBarProgress(env, s_seekFps, fpsProgress);
        AddViewWithMargins(env, s_tabLayoutDisplay, s_seekFps, 12);

        s_chkShowFloatingBadge = CreateCheckBox(env, activity, "Show Floating 'DT' Menu Badge", Config::Current.show_floating_badge.load());
        AddViewWithMargins(env, s_tabLayoutDisplay, s_chkShowFloatingBadge, 6);

        AddViewWithMargins(env, root, s_tabLayoutDisplay, 6);

        // ====================================================================
        // TAB 3: Diagnostics
        // ====================================================================
        jobject tab3 = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tab3, setOrientMid, 1 /*VERTICAL*/);
        s_tabLayoutDev = env->NewGlobalRef(tab3);

        jobject diagCard = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(diagCard, setOrientMid, 1 /*VERTICAL*/);
        SetViewBgColor(env, diagCard, (jint)0xFF1E2330, 12.0f * density, (jint)0xFF2A3142, (jint)(1.0f * density));
        env->CallVoidMethod(diagCard, setPadMid, (int)(12.0f * density), (int)(10.0f * density), (int)(12.0f * density), (int)(10.0f * density));

        jobject diagTitle = CreateLabelTextView(env, activity, "DaringTact Native Mod — Managed via HachiDroid", 12.5f, (jint)0xFF818CF8, true);
        AddViewWithMargins(env, diagCard, diagTitle, 4);

        s_tvPatchStatus = CreateLabelTextView(env, activity, "Status: Ready", 11.0f, (jint)0xFF38BDF8, false);
        AddViewWithMargins(env, diagCard, s_tvPatchStatus, 4);

        size_t pluginCount = PluginManager::GetPluginCount();
        std::string pluginText = "Active Plugins: " + std::to_string(pluginCount);
        jobject tvPlugins = CreateLabelTextView(env, activity, pluginText, 11.0f, (jint)0xFF34D399, false);
        AddViewWithMargins(env, diagCard, tvPlugins, 4);

        AddViewWithMargins(env, s_tabLayoutDev, diagCard, 12);

        // Debug settings gate & logging
        s_chkEnableTranslationDebug = CreateCheckBox(env, activity, "Enable translation debug settings", Config::Current.enable_translation_debug.load());
        AddViewWithMargins(env, s_tabLayoutDev, s_chkEnableTranslationDebug, 4);

        s_chkVerboseDebugLogging = CreateCheckBox(env, activity, "Verbose Debug Logging", s_verboseDebugLogging.load());
        AddViewWithMargins(env, s_tabLayoutDev, s_chkVerboseDebugLogging, 4);

        std::string logPath = Config::GetModDirectory() + "/daringtact.log";
        s_tvLogPathSummary = CreateLabelTextView(env, activity, "Log: " + logPath, 10.5f, (jint)0xFF64748B, false);
        AddViewWithMargins(env, s_tabLayoutDev, s_tvLogPathSummary, 6);

        s_btnFlushUntranslatedDumps = CreateActionButton(env, activity, "Flush Untranslated JP Dumps", (jint)0xFF475569, 11.5f);
        AddViewWithMargins(env, s_tabLayoutDev, s_btnFlushUntranslatedDumps, 6);

        AddViewWithMargins(env, root, s_tabLayoutDev, 6);

        // ====================================================================
        // TAB 4 (Hidden unless enable_translation_debug): Translation Debug
        // ====================================================================
        jobject tab4 = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tab4, setOrientMid, 1 /*VERTICAL*/);
        s_tabLayoutTranslationDebug = env->NewGlobalRef(tab4);

        jobject hdrLayers = CreateLabelTextView(env, activity, "Specific Translation Layers", 12.5f, (jint)0xFF38BDF8, true);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, hdrLayers, 4);

        jobject catGrid = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(catGrid, setOrientMid, 0 /*HORIZONTAL*/);

        jobject colLeft = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(colLeft, setOrientMid, 1 /*VERTICAL*/);
        jobject colRight = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(colRight, setOrientMid, 1 /*VERTICAL*/);

        s_chkUiStrings = CreateCheckBox(env, activity, "UI Strings", Config::Current.enable_ui_translation.load());
        s_chkMasterDb = CreateCheckBox(env, activity, "MasterDB", Config::Current.enable_master_translation.load());
        s_chkStoryDialogue = CreateCheckBox(env, activity, "Story Dialogue", Config::Current.enable_story_translation.load());
        s_chkCustomFont = CreateCheckBox(env, activity, "Custom Font", Config::Current.enable_custom_font.load());

        s_chkUiAtlases = CreateCheckBox(env, activity, "UI Atlases", Config::Current.enable_texture_replacement.load());
        s_chkTextSettings = CreateCheckBox(env, activity, "Text Settings", Config::Current.enable_text_settings.load());
        s_chkAutoFitOverflow = CreateCheckBox(env, activity, "Auto-Fit Overflow", Config::Current.auto_shrink_single_line.load());
        s_chkBundleRedirection = CreateCheckBox(env, activity, "Bundle Redirect", Config::Current.enable_bundle_redirection.load());

        AddViewWithMargins(env, colLeft, s_chkUiStrings, 4);
        AddViewWithMargins(env, colLeft, s_chkMasterDb, 4);
        AddViewWithMargins(env, colLeft, s_chkStoryDialogue, 4);
        AddViewWithMargins(env, colLeft, s_chkCustomFont, 4);

        AddViewWithMargins(env, colRight, s_chkUiAtlases, 4);
        AddViewWithMargins(env, colRight, s_chkTextSettings, 4);
        AddViewWithMargins(env, colRight, s_chkAutoFitOverflow, 4);
        AddViewWithMargins(env, colRight, s_chkBundleRedirection, 4);

        AddViewWithMargins(env, catGrid, colLeft, 4, 1);
        AddViewWithMargins(env, catGrid, colRight, 4, 1);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, catGrid, 8);

        // Font scale preset buttons & seekbar
        char scaleBuf[64];
        snprintf(scaleBuf, sizeof(scaleBuf), "Font Scale: %.2fx (%d%%)", Config::Current.global_font_scale_pct.load() / 100.0f, Config::Current.global_font_scale_pct.load());
        s_tvFontScaleLabel = CreateLabelTextView(env, activity, scaleBuf, 12.5f, (jint)0xFFE2E8F0, true);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_tvFontScaleLabel, 4);

        jobject fontPresetRow = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(fontPresetRow, setOrientMid, 0 /*HORIZONTAL*/);
        s_btnFontPreset80 = CreateActionButton(env, activity, "0.80x", (jint)0xFF334155, 11.5f);
        s_btnFontPreset90 = CreateActionButton(env, activity, "0.90x", (jint)0xFF334155, 11.5f);
        s_btnFontPreset100 = CreateActionButton(env, activity, "1.00x", (jint)0xFF334155, 11.5f);
        AddViewWithMargins(env, fontPresetRow, s_btnFontPreset80, 4, 1);
        AddViewWithMargins(env, fontPresetRow, s_btnFontPreset90, 4, 1);
        AddViewWithMargins(env, fontPresetRow, s_btnFontPreset100, 4, 1);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, fontPresetRow, 6);

        UpdateTab2PresetHighlights(env, Config::Current.target_fps.load(), Config::Current.global_font_scale_pct.load());

        jobject seekFontObj = env->NewObject(seekCls, seekCtor, activity);
        env->CallVoidMethod(seekFontObj, setMaxMid, 60); // 0..60 -> 70%..130%
        s_seekFontScale = env->NewGlobalRef(seekFontObj);
        int fontProgress = std::clamp(Config::Current.global_font_scale_pct.load(), 70, 130) - 70;
        SetSeekBarProgress(env, s_seekFontScale, fontProgress);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_seekFontScale, 10);

        // Asset Dumps
        jobject hdrDumps = CreateLabelTextView(env, activity, "Asset & String Dumps", 12.5f, (jint)0xFF38BDF8, true);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, hdrDumps, 4);

        s_chkDumpMissingStrings = CreateCheckBox(env, activity, "Dump Untranslated Strings", Config::Current.dump_missing_strings.load());
        s_chkDumpTextures = CreateCheckBox(env, activity, "Dump Textures & Atlases", Config::Current.dump_textures.load());
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_chkDumpMissingStrings, 4);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_chkDumpTextures, 8);

        // Active UI Paths Inspector
        jobject hdrPaths = CreateLabelTextView(env, activity, "Active UI Paths (Label Inspector)", 12.5f, (jint)0xFF38BDF8, true);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, hdrPaths, 4);

        s_btnScanActiveUiPaths = CreateActionButton(env, activity, "Scan Active UI Paths", (jint)0xFF2563EB, 11.5f);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_btnScanActiveUiPaths, 6);

        s_tvActiveUiPaths = CreateLabelTextView(env, activity, "Tap 'Scan Active UI Paths' to list currently active UILabel hierarchy paths.", 10.5f, (jint)0xFFCBD5E1, false);
        SetViewBgColor(env, s_tvActiveUiPaths, (jint)0xFF0F172A, 8.0f * density, (jint)0xFF334155, (jint)(1.0f * density));
        {
            jclass tvCls = env->FindClass("android/widget/TextView");
            jmethodID setSelMid = env->GetMethodID(tvCls, "setTextIsSelectable", "(Z)V");
            if (setSelMid) env->CallVoidMethod(s_tvActiveUiPaths, setSelMid, JNI_TRUE);
        }
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_tvActiveUiPaths, 10);

        // Text Debugger Capture
        jobject hdrTextDbg = CreateLabelTextView(env, activity, "Text Debugger", 12.5f, (jint)0xFF38BDF8, true);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, hdrTextDbg, 4);

        s_chkTextDebugCapture = CreateCheckBox(env, activity, "Capture Text Lookups", Translation::IsTextDebugEnabled());
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_chkTextDebugCapture, 4);

        jobject tdBtnRow = env->NewObject(linearCls, linearCtor, activity);
        env->CallVoidMethod(tdBtnRow, setOrientMid, 0 /*HORIZONTAL*/);
        s_btnTextDebugRefresh = CreateActionButton(env, activity, "Refresh Log", (jint)0xFF334155, 11.0f);
        s_btnTextDebugClear = CreateActionButton(env, activity, "Clear Log", (jint)0xFF475569, 11.0f);
        AddViewWithMargins(env, tdBtnRow, s_btnTextDebugRefresh, 4, 1);
        AddViewWithMargins(env, tdBtnRow, s_btnTextDebugClear, 4, 1);
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, tdBtnRow, 6);

        s_tvTextDebugPreview = CreateLabelTextView(env, activity, "Enable 'Capture Text Lookups' and tap 'Refresh Log' to view recent lookups.", 10.5f, (jint)0xFFCBD5E1, false);
        SetViewBgColor(env, s_tvTextDebugPreview, (jint)0xFF0F172A, 8.0f * density, (jint)0xFF334155, (jint)(1.0f * density));
        AddViewWithMargins(env, s_tabLayoutTranslationDebug, s_tvTextDebugPreview, 6);

        AddViewWithMargins(env, root, s_tabLayoutTranslationDebug, 6);

        // Attach root layout to ScrollView and set as dialog content
        env->CallVoidMethod(scroll, scrollAddViewMid, root);
        env->CallVoidMethod(s_dialog, setContentViewMid, scroll);

        // Size dialog card: min(screenWidth * 0.92, 480dp), height <= 82%
        jobject win = env->CallObjectMethod(s_dialog, getWindowMid);
        if (win) {
            // Get screen metrics
            jclass ctxCls = env->FindClass("android/content/Context");
            jmethodID getResMid = env->GetMethodID(ctxCls, "getResources", "()Landroid/content/res/Resources;");
            jobject res = env->CallObjectMethod(activity, getResMid);
            int screenWidthPx = 1080;
            int screenHeightPx = 1920;
            if (res) {
                jclass resCls = env->FindClass("android/content/res/Resources");
                jmethodID getDmMid = env->GetMethodID(resCls, "getDisplayMetrics", "()Landroid/util/DisplayMetrics;");
                jobject dm = env->CallObjectMethod(res, getDmMid);
                if (dm) {
                    jclass dmCls = env->FindClass("android/util/DisplayMetrics");
                    jfieldID wFid = env->GetFieldID(dmCls, "widthPixels", "I");
                    jfieldID hFid = env->GetFieldID(dmCls, "heightPixels", "I");
                    screenWidthPx = env->GetIntField(dm, wFid);
                    screenHeightPx = env->GetIntField(dm, hFid);
                    env->DeleteLocalRef(dm);
                    env->DeleteLocalRef(dmCls);
                }
                env->DeleteLocalRef(res);
                env->DeleteLocalRef(resCls);
            }

            int maxCardWidthPx = (int)(480.0f * density);
            int cardWidthPx = std::min((int)(screenWidthPx * 0.92f), maxCardWidthPx);
            int cardHeightPx = (int)(screenHeightPx * 0.82f);

            env->CallVoidMethod(win, setLayoutMid, (jint)cardWidthPx, (jint)cardHeightPx);
            env->DeleteLocalRef(win);
        }

        // Initialize active tab to Tab 0
        SwitchToTab(env, 0);
        RefreshTranslationsSummary(env);
        Logger::Log("[AndroidGUI] Built compact 3-tab modal card on Main UI Thread!");
    }

    // ------------------------------------------------------------------------
    // Tab Navigation & View Synchronization
    // ------------------------------------------------------------------------
    static void SwitchToTab(JNIEnv* env, int tabIdx) {
        if (tabIdx == 3 && !Config::Current.enable_translation_debug.load()) {
            tabIdx = 0;
        }
        s_activeTab = tabIdx;
        const int VISIBLE = 0;
        const int GONE = 8;
        SetViewVisibility(env, s_tabLayoutTranslations,     (tabIdx == 0) ? VISIBLE : GONE);
        SetViewVisibility(env, s_tabLayoutDisplay,          (tabIdx == 1) ? VISIBLE : GONE);
        SetViewVisibility(env, s_tabLayoutDev,              (tabIdx == 2) ? VISIBLE : GONE);
        SetViewVisibility(env, s_tabLayoutTranslationDebug, (tabIdx == 3) ? VISIBLE : GONE);

        SetViewBgColor(env, s_tabBtnTranslations,     (tabIdx == 0) ? (jint)0xFF2563EB : (jint)0xFF1E293B, 10.0f);
        SetViewBgColor(env, s_tabBtnDisplay,          (tabIdx == 1) ? (jint)0xFF2563EB : (jint)0xFF1E293B, 10.0f);
        SetViewBgColor(env, s_tabBtnDev,              (tabIdx == 2) ? (jint)0xFF2563EB : (jint)0xFF1E293B, 10.0f);
        SetViewBgColor(env, s_tabBtnTranslationDebug, (tabIdx == 3) ? (jint)0xFF2563EB : (jint)0xFF1E293B, 10.0f);

        if (tabIdx == 0) {
            RefreshTranslationsSummary(env);
        } else if (tabIdx == 2) {
            RefreshOtaViewStatus(env);
        }
    }

    static void RefreshTranslationsSummary(JNIEnv* env) {
        if (!s_statsSummaryTv) return;
        char buf[512];
        snprintf(buf, sizeof(buf),
                 "Loaded: ConstText: %zu | UI Paths: %zu | MasterDB: %zu | Stories: %zu | TextSettings: %s | Atlas/Tex: %zu",
                 Translation::GetLoadedConstTextCount(),
                 Translation::GetLoadedUIPathCount(),
                 Translation::GetLoadedMasterDBCount(),
                 Translation::GetLoadedStoryTimelineCount(),
                 TextSettingManager::HasAnySettings() ? "Yes" : "No",
                 TextureManager::GetLoadedTextureCount());
        SetTextViewText(env, s_statsSummaryTv, buf);
    }

    static void RefreshOtaViewStatus(JNIEnv* env) {
        if (!s_dialog) return;

        std::string statusMsg = OtaUpdater::GetStatusMessage();
        int progressPct = OtaUpdater::GetSyncProgressPercent();

        if (s_tvPatchStatus) {
            SetTextViewText(env, s_tvPatchStatus, "Status: " + statusMsg);
        }

        if (s_tvPriconneTlStatus) {
            SetTextViewText(env, s_tvPriconneTlStatus, "Status: " + statusMsg);
        }

        if (s_pbPriconneTl) {
            SetSeekBarProgress(env, s_pbPriconneTl, progressPct);
        }

        if (s_tvPriconneTlSha) {
            std::string installedVer = OtaUpdater::GetInstalledVersion();
            std::string remoteVer = OtaUpdater::GetRemoteVersion();
            std::string label = "Installed Version: " + installedVer;
            if (!remoteVer.empty()) {
                label += " | Latest: " + remoteVer;
            }
            SetTextViewText(env, s_tvPriconneTlSha, label);
        }
    }

    static void SyncControlsFromConfig(JNIEnv* env) {
        bool master = Config::Current.enable_ui_translation.load() ||
                      Config::Current.enable_master_translation.load() ||
                      Config::Current.enable_story_translation.load();
        s_lastMaster = master;
        SetCompoundButtonChecked(env, s_chkMasterTranslations, master);

        bool tlDebug = Config::Current.enable_translation_debug.load();
        SetCompoundButtonChecked(env, s_chkEnableTranslationDebug, tlDebug);
        SetViewVisibility(env, s_tabBtnTranslationDebug, tlDebug ? 0 /*VISIBLE*/ : 8 /*GONE*/);
        if (!tlDebug && s_activeTab == 3) {
            SwitchToTab(env, 0);
        }

        SetCompoundButtonChecked(env, s_chkUiStrings, Config::Current.enable_ui_translation.load());
        SetCompoundButtonChecked(env, s_chkMasterDb, Config::Current.enable_master_translation.load());
        SetCompoundButtonChecked(env, s_chkStoryDialogue, Config::Current.enable_story_translation.load());
        SetCompoundButtonChecked(env, s_chkUiAtlases, Config::Current.enable_texture_replacement.load());
        SetCompoundButtonChecked(env, s_chkTextSettings, Config::Current.enable_text_settings.load());
        SetCompoundButtonChecked(env, s_chkAutoFitOverflow, Config::Current.auto_shrink_single_line.load());
        SetCompoundButtonChecked(env, s_chkCustomFont, Config::Current.enable_custom_font.load());
        SetCompoundButtonChecked(env, s_chkBundleRedirection, Config::Current.enable_bundle_redirection.load());
        SetCompoundButtonChecked(env, s_chkDumpMissingStrings, Config::Current.dump_missing_strings.load());
        SetCompoundButtonChecked(env, s_chkDumpTextures, Config::Current.dump_textures.load());
        SetCompoundButtonChecked(env, s_chkTextDebugCapture, Translation::IsTextDebugEnabled());

        int fps = std::clamp(Config::Current.target_fps.load(), 30, 120);
        SetSeekBarProgress(env, s_seekFps, fps - 30);
        char fpsBuf[64];
        snprintf(fpsBuf, sizeof(fpsBuf), "Target FPS: %d FPS (30 - 120)", fps);
        SetTextViewText(env, s_tvFpsLabel, fpsBuf);

        int fontScale = std::clamp(Config::Current.global_font_scale_pct.load(), 70, 130);
        SetSeekBarProgress(env, s_seekFontScale, fontScale - 70);
        char fontBuf[64];
        snprintf(fontBuf, sizeof(fontBuf), "Font Scale: %.2fx (%d%%)", fontScale / 100.0f, fontScale);
        SetTextViewText(env, s_tvFontScaleLabel, fontBuf);

        UpdateTab2PresetHighlights(env, fps, fontScale);

        SetCompoundButtonChecked(env, s_chkShowFloatingBadge, Config::Current.show_floating_badge.load());

        RefreshTranslationsSummary(env);
        RefreshOtaViewStatus(env);
    }

    // ------------------------------------------------------------------------
    // Main-Thread Event-Driven Dialog Polling (Active Only While Shown)
    // ------------------------------------------------------------------------
    static void PollDialogInteractions(JNIEnv* env, jobject /*activity*/) {
        if (!s_dialog) return;
        jclass dialogCls = env->FindClass("android/app/Dialog");
        jmethodID isShowingMid = env->GetMethodID(dialogCls, "isShowing", "()Z");
        jmethodID dismissMid = env->GetMethodID(dialogCls, "dismiss", "()V");

        bool showing = env->CallBooleanMethod(s_dialog, isShowingMid) == JNI_TRUE;
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            showing = false;
        }
        s_menuVisible.store(showing);
        if (!showing) {
            if (Config::Current.show_floating_badge.load()) {
                ArmIdleBadgeTimer();
            } else {
                DisarmActiveTimer();
            }
            return;
        }

        static bool s_lastOtaBusy = false;
        bool otaBusy = OtaUpdater::IsBusy();
        if (otaBusy) {
            if (s_pbPriconneTl) {
                SetSeekBarProgress(env, s_pbPriconneTl, OtaUpdater::GetSyncProgressPercent());
            }
            if (s_tvPriconneTlStatus) {
                SetTextViewText(env, s_tvPriconneTlStatus, "Status: " + OtaUpdater::GetStatusMessage());
            }
            if (s_tvPatchStatus) {
                SetTextViewText(env, s_tvPatchStatus, "Status: " + OtaUpdater::GetStatusMessage());
            }
        } else if (s_lastOtaBusy) {
            RefreshOtaViewStatus(env);
            RefreshTranslationsSummary(env);
        }
        s_lastOtaBusy = otaBusy;

        // Close button [X]
        if (ConsumeToggleAction(env, s_btnCloseMenu)) {
            env->CallVoidMethod(s_dialog, dismissMid);
            s_menuVisible.store(false);
            if (Config::Current.show_floating_badge.load()) {
                ArmIdleBadgeTimer();
            } else {
                DisarmActiveTimer();
            }
            Logger::Log("[AndroidGUI] Dialog dismissed via close button.");
            return;
        }

        // Floating badge tap while dialog is showing -> dismiss dialog
        if (s_floatingBadge && ConsumeToggleAction(env, s_floatingBadge)) {
            env->CallVoidMethod(s_dialog, dismissMid);
            s_menuVisible.store(false);
            if (Config::Current.show_floating_badge.load()) {
                ArmIdleBadgeTimer();
            } else {
                DisarmActiveTimer();
            }
            Logger::Log("[AndroidGUI] Dialog dismissed via floating badge tap.");
            return;
        }

        // Tab switches
        if (ConsumeToggleAction(env, s_tabBtnTranslations)) {
            SwitchToTab(env, 0);
        } else if (ConsumeToggleAction(env, s_tabBtnDisplay)) {
            SwitchToTab(env, 1);
        } else if (ConsumeToggleAction(env, s_tabBtnDev)) {
            SwitchToTab(env, 2);
        } else if (ConsumeToggleAction(env, s_tabBtnTranslationDebug)) {
            if (Config::Current.enable_translation_debug.load()) {
                SwitchToTab(env, 3);
            }
        }

        // Tab 1 interactions: Translations & Sync
        if (s_activeTab == 0) {
            // Master translation toggle
            bool master = GetCompoundButtonChecked(env, s_chkMasterTranslations);
            if (master != s_lastMaster) {
                s_lastMaster = master;
                Config::Current.enable_ui_translation.store(master);
                Config::Current.enable_master_translation.store(master);
                Config::Current.enable_story_translation.store(master);
                Config::Current.enable_texture_replacement.store(master);
                SetCompoundButtonChecked(env, s_chkUiStrings, master);
                SetCompoundButtonChecked(env, s_chkMasterDb, master);
                SetCompoundButtonChecked(env, s_chkStoryDialogue, master);
                SetCompoundButtonChecked(env, s_chkUiAtlases, master);
                UIHook::RequestRefreshLabels();
                Config::Save();
            }

            // PriconneRe-TL Upstream Sync buttons
            if (ConsumeToggleAction(env, s_btnPriconneTlSync)) {
                SetTextViewText(env, s_tvPriconneTlStatus, "Checking upstream git trees...");
                OtaUpdater::UpdateTranslationsAsync();
            }
            if (ConsumeToggleAction(env, s_btnReloadLocalFiles)) {
                Translation::Reload();
                TextureManager::Reload();
                TextSettingManager::Reload();
                FontManager::Reload();
                UIHook::SyncUIFonts();
                UIHook::RequestRefreshLabels();
                RefreshTranslationsSummary(env);
                SetTextViewText(env, s_tvPriconneTlStatus, "Reloaded all local translation files!");
            }
        }

        // Tab 2 interactions: Display & FPS
        if (s_activeTab == 1) {
            bool fpsChanged = false;

            // FPS Presets: 30 / 60 / 120
            static int s_lastSeekFps = -1;
            static int s_presetCooldownFps = 0;
            if (ConsumeToggleAction(env, s_btnFps30)) {
                Config::Current.target_fps.store(30);
                SetSeekBarProgress(env, s_seekFps, 0);
                s_lastSeekFps = 0;
                s_presetCooldownFps = 5;
                fpsChanged = true;
            } else if (ConsumeToggleAction(env, s_btnFps60)) {
                Config::Current.target_fps.store(60);
                SetSeekBarProgress(env, s_seekFps, 30);
                s_lastSeekFps = 30;
                s_presetCooldownFps = 5;
                fpsChanged = true;
            } else if (ConsumeToggleAction(env, s_btnFps120)) {
                Config::Current.target_fps.store(120);
                SetSeekBarProgress(env, s_seekFps, 90);
                s_lastSeekFps = 90;
                s_presetCooldownFps = 5;
                fpsChanged = true;
            } else {
                // Custom FPS SeekBar
                int currentSeek = GetSeekBarProgress(env, s_seekFps);
                if (s_presetCooldownFps > 0) {
                    s_presetCooldownFps--;
                    if (currentSeek == s_lastSeekFps) {
                        s_presetCooldownFps = 0;
                    }
                } else if (s_lastSeekFps >= 0 && currentSeek != s_lastSeekFps) {
                    s_lastSeekFps = currentSeek;
                    int seekFpsVal = 30 + currentSeek;
                    Config::Current.target_fps.store(seekFpsVal);
                    fpsChanged = true;
                } else if (s_lastSeekFps < 0) {
                    s_lastSeekFps = currentSeek;
                }
            }

            if (fpsChanged) {
                Config::Current.fps_unlock.store(true);
                int curFps = Config::Current.target_fps.load();
                char fpsBuf[64];
                snprintf(fpsBuf, sizeof(fpsBuf), "Target FPS: %d FPS (30 - 120)", curFps);
                SetTextViewText(env, s_tvFpsLabel, fpsBuf);
                UpdateTab2PresetHighlights(env, curFps, Config::Current.global_font_scale_pct.load());
                GraphicsHook::Apply();
                Config::Save();
            }

            // Show Floating 'DT' Menu Badge toggle
            bool showBadge = GetCompoundButtonChecked(env, s_chkShowFloatingBadge);
            if (showBadge != Config::Current.show_floating_badge.load()) {
                Config::Current.show_floating_badge.store(showBadge);
                Config::Save();
                if (s_floatingBadge) {
                    SetViewVisibility(env, s_floatingBadge, showBadge ? 0 /*VISIBLE*/ : 8 /*GONE*/);
                }
            }
        }

        // Tab 3 interactions: Diagnostics
        if (s_activeTab == 2) {
            RefreshOtaViewStatus(env);

            // Gate for hidden Translation Debug tab
            bool tlDebug = GetCompoundButtonChecked(env, s_chkEnableTranslationDebug);
            if (tlDebug != Config::Current.enable_translation_debug.load()) {
                Config::Current.enable_translation_debug.store(tlDebug);
                Config::Save();
                SetViewVisibility(env, s_tabBtnTranslationDebug, tlDebug ? 0 /*VISIBLE*/ : 8 /*GONE*/);
            }

            // Verbose logging toggle
            bool verbose = GetCompoundButtonChecked(env, s_chkVerboseDebugLogging);
            if (verbose != s_verboseDebugLogging.load()) {
                s_verboseDebugLogging.store(verbose);
            }

            // Flush untranslated JP dumps
            if (ConsumeToggleAction(env, s_btnFlushUntranslatedDumps)) {
                Translation::FlushDumpedMasterDB();
                Translation::FlushDumpedUIPaths();
                SetTextViewText(env, s_tvPatchStatus, "Flushed dumps to DaringTact/dumps/!");
            }
        }

        // Tab 4 interactions (Hidden): Translation Debug
        if (s_activeTab == 3 && Config::Current.enable_translation_debug.load()) {
            bool changed = false;
            bool refreshLabels = false;
            bool syncFonts = false;

            auto syncCategory = [&](jobject chk, std::atomic<bool>& field, bool triggersRefresh, bool triggersFonts) {
                bool v = GetCompoundButtonChecked(env, chk);
                if (v != field.load()) {
                    field.store(v);
                    changed = true;
                    if (triggersRefresh) refreshLabels = true;
                    if (triggersFonts) syncFonts = true;
                }
            };

            syncCategory(s_chkUiStrings, Config::Current.enable_ui_translation, true, false);
            syncCategory(s_chkMasterDb, Config::Current.enable_master_translation, false, false);
            syncCategory(s_chkStoryDialogue, Config::Current.enable_story_translation, false, false);
            syncCategory(s_chkUiAtlases, Config::Current.enable_texture_replacement, false, false);
            syncCategory(s_chkTextSettings, Config::Current.enable_text_settings, true, true);
            syncCategory(s_chkAutoFitOverflow, Config::Current.auto_shrink_single_line, true, false);
            syncCategory(s_chkBundleRedirection, Config::Current.enable_bundle_redirection, false, false);
            syncCategory(s_chkDumpMissingStrings, Config::Current.dump_missing_strings, false, false);
            syncCategory(s_chkDumpTextures, Config::Current.dump_textures, false, false);

            bool customFont = GetCompoundButtonChecked(env, s_chkCustomFont);
            if (customFont != Config::Current.enable_custom_font.load()) {
                Config::Current.enable_custom_font.store(customFont);
                FontManager::Reload();
                syncFonts = true;
                changed = true;
            }

            // Update master checkbox reflection if ui/master/story changed
            bool master = Config::Current.enable_ui_translation.load() ||
                          Config::Current.enable_master_translation.load() ||
                          Config::Current.enable_story_translation.load();
            if (master != s_lastMaster) {
                s_lastMaster = master;
                SetCompoundButtonChecked(env, s_chkMasterTranslations, master);
            }

            // Font Presets: 0.80x / 0.90x / 1.00x
            bool fontChanged = false;
            static int s_lastSeekFont = -1;
            static int s_presetCooldownFont = 0;
            if (ConsumeToggleAction(env, s_btnFontPreset80)) {
                Config::Current.global_font_scale_pct.store(80);
                SetSeekBarProgress(env, s_seekFontScale, 10);
                s_lastSeekFont = 10;
                s_presetCooldownFont = 5;
                fontChanged = true;
            } else if (ConsumeToggleAction(env, s_btnFontPreset90)) {
                Config::Current.global_font_scale_pct.store(90);
                SetSeekBarProgress(env, s_seekFontScale, 20);
                s_lastSeekFont = 20;
                s_presetCooldownFont = 5;
                fontChanged = true;
            } else if (ConsumeToggleAction(env, s_btnFontPreset100)) {
                Config::Current.global_font_scale_pct.store(100);
                SetSeekBarProgress(env, s_seekFontScale, 30);
                s_lastSeekFont = 30;
                s_presetCooldownFont = 5;
                fontChanged = true;
            } else {
                int currentSeek = GetSeekBarProgress(env, s_seekFontScale);
                if (s_presetCooldownFont > 0) {
                    s_presetCooldownFont--;
                    if (currentSeek == s_lastSeekFont) {
                        s_presetCooldownFont = 0;
                    }
                } else if (s_lastSeekFont >= 0 && currentSeek != s_lastSeekFont) {
                    s_lastSeekFont = currentSeek;
                    int seekFontVal = 70 + currentSeek;
                    Config::Current.global_font_scale_pct.store(seekFontVal);
                    fontChanged = true;
                } else if (s_lastSeekFont < 0) {
                    s_lastSeekFont = currentSeek;
                }
            }

            if (fontChanged) {
                int curFont = Config::Current.global_font_scale_pct.load();
                char fontBuf[64];
                snprintf(fontBuf, sizeof(fontBuf), "Font Scale: %.2fx (%d%%)", curFont / 100.0f, curFont);
                SetTextViewText(env, s_tvFontScaleLabel, fontBuf);
                UpdateTab2PresetHighlights(env, Config::Current.target_fps.load(), curFont);
                syncFonts = true;
                refreshLabels = true;
                changed = true;
            }

            if (syncFonts) UIHook::SyncUIFonts();
            if (refreshLabels) UIHook::RequestRefreshLabels();
            if (changed) Config::Save();

            // Active UI Paths scanner
            if (ConsumeToggleAction(env, s_btnScanActiveUiPaths)) {
                auto labels = UIHook::GetRecentInspectorLabels();
                if (labels.empty()) {
                    SetTextViewText(env, s_tvActiveUiPaths, "No active UILabels captured on screen.");
                } else {
                    std::string out = "Active UI Paths (" + std::to_string(labels.size()) + "):\n";
                    size_t shown = 0;
                    for (const auto& entry : labels) {
                        out += "\n[" + std::to_string(++shown) + "] " + entry.hierarchyPath;
                        if (!entry.currentText.empty()) {
                            std::string preview = entry.currentText;
                            for (char& ch : preview) {
                                if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
                            }
                            if (preview.size() > 80) preview = preview.substr(0, 77) + "...";
                            out += "\n    Text: " + preview;
                        }
                        if (shown >= 60) {
                            if (labels.size() > shown) {
                                out += "\n\n... (" + std::to_string(labels.size() - shown) + " more)";
                            }
                            break;
                        }
                    }
                    SetTextViewText(env, s_tvActiveUiPaths, out);
                }
            }

            // Text Debugger Capture controls
            bool capture = GetCompoundButtonChecked(env, s_chkTextDebugCapture);
            if (capture != Translation::IsTextDebugEnabled()) {
                Translation::SetTextDebugEnabled(capture);
            }
            if (ConsumeToggleAction(env, s_btnTextDebugClear)) {
                Translation::ClearTextDebugHistory();
                SetTextViewText(env, s_tvTextDebugPreview, "Cleared captured lookup log.");
            }
            if (ConsumeToggleAction(env, s_btnTextDebugRefresh)) {
                auto entries = Translation::GetTextDebugHistory();
                if (entries.empty()) {
                    SetTextViewText(env, s_tvTextDebugPreview, "No lookup entries captured yet.");
                } else {
                    std::string out = "Recent Lookups (" + std::to_string(entries.size()) + "):\n";
                    size_t count = 0;
                    for (const auto& e : entries) {
                        std::string preview = !e.translated.empty() ? e.translated : e.original;
                        for (char& ch : preview) {
                            if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
                        }
                        if (preview.size() > 64) preview = preview.substr(0, 61) + "...";
                        out += "\n[" + e.section + "/" + e.sourceType + "] " + (e.matched ? "OK" : "MISS");
                        if (!e.context.empty()) out += " | " + e.context;
                        out += "\n  " + preview;
                        if (++count >= 15) break;
                    }
                    SetTextViewText(env, s_tvTextDebugPreview, out);
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // Looper Event & Active Timer Handling
    // ------------------------------------------------------------------------
    static void ArmActiveTimer() {
        if (s_activeTimerFd < 0) return;
        struct itimerspec spec{};
        spec.it_interval.tv_sec = 0;
        spec.it_interval.tv_nsec = 80 * 1000000; // 80ms interval while modal is active
        spec.it_value.tv_sec = 0;
        spec.it_value.tv_nsec = 80 * 1000000;
        timerfd_settime(s_activeTimerFd, 0, &spec, nullptr);
    }

    static void ArmIdleBadgeTimer() {
        if (s_activeTimerFd < 0) return;
        struct itimerspec spec{};
        spec.it_interval.tv_sec = 0;
        spec.it_interval.tv_nsec = 150 * 1000000; // 150ms idle interval while modal is closed
        spec.it_value.tv_sec = 0;
        spec.it_value.tv_nsec = 150 * 1000000;
        timerfd_settime(s_activeTimerFd, 0, &spec, nullptr);
    }

    static void DisarmActiveTimer() {
        if (s_activeTimerFd < 0) return;
        struct itimerspec spec{}; // zero disarms timer
        timerfd_settime(s_activeTimerFd, 0, &spec, nullptr);
    }

    static void ToggleInGameMenu() {
        ToggleMenu();
    }

    static int OnActiveTimerEvent(int fd, int /*events*/, void* /*data*/) {
        uint64_t expirations = 0;
        read(fd, &expirations, sizeof(expirations));

        JavaVM* vm = OtaUpdater::GetJavaVM();
        if (!vm) return 1;
        JNIEnv* env = nullptr;
        if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK || !env) {
            return 1;
        }

        if (env->PushLocalFrame(64) < 0) return 1;

        jobject activity = GetCurrentActivity(env);
        if (activity) {
            if (!s_menuVisible.load()) {
                if (Config::Current.show_floating_badge.load()) {
                    EnsureFloatingBadge(env, activity);
                    if (s_floatingBadge && ConsumeToggleAction(env, s_floatingBadge)) {
                        Logger::Log("[AndroidGUI] Floating 'DT' badge tap detected in idle timer!");
                        ToggleInGameMenu();
                    }
                } else {
                    DisarmActiveTimer();
                }
            } else {
                PollDialogInteractions(env, activity);
            }
            env->DeleteLocalRef(activity);
        } else if (!s_menuVisible.load() && !Config::Current.show_floating_badge.load()) {
            DisarmActiveTimer();
        }

        CheckAndLogJniException(env, "OnActiveTimerEvent");
        env->PopLocalFrame(nullptr);
        return 1;
    }

    static int OnMainLooperEvent(int fd, int /*events*/, void* /*data*/) {
        uint64_t val = 0;
        read(fd, &val, sizeof(val));

        pid_t tid = gettid();
        pid_t pid = getpid();
        char logBuf[128];
        snprintf(logBuf, sizeof(logBuf), "[AndroidGUI] OnMainLooperEvent callback triggered on thread tid=%d (pid=%d, isMain=%s)",
                 (int)tid, (int)pid, (tid == pid) ? "true" : "false");
        Logger::Log(logBuf);

        // Check for adb command line trigger file (.toggle_menu)
        std::string triggerFile = Config::GetModDirectory() + "/.toggle_menu";
        if (access(triggerFile.c_str(), F_OK) == 0) {
            unlink(triggerFile.c_str());
            s_requestToggle.store(true);
        }

        JavaVM* vm = OtaUpdater::GetJavaVM();
        if (!vm) return 1;
        JNIEnv* env = nullptr;
        if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK || !env) {
            return 1;
        }

        if (env->PushLocalFrame(64) < 0) return 1;

        jobject activity = GetCurrentActivity(env);
        if (activity) {
            EnsureFloatingBadge(env, activity);

            if (s_requestBadgeUpdate.exchange(false)) {
                bool show = Config::Current.show_floating_badge.load();
                if (s_floatingBadge) {
                    SetViewVisibility(env, s_floatingBadge, show ? 0 /*VISIBLE*/ : 8 /*GONE*/);
                }
                if (!s_menuVisible.load()) {
                    if (show) {
                        ArmIdleBadgeTimer();
                    } else {
                        DisarmActiveTimer();
                    }
                }
            }

            if (s_requestStatusRefresh.exchange(false)) {
                if (s_menuVisible.load()) {
                    RefreshTranslationsSummary(env);
                    RefreshOtaViewStatus(env);
                }
            }

            // Check if floating badge was clicked
            if (s_floatingBadge && ConsumeToggleAction(env, s_floatingBadge)) {
                s_requestToggle.store(true);
            }

            if (s_requestToggle.exchange(false)) {
                BuildDialogIfNeeded(env, activity);
                if (s_dialog) {
                    jclass dialogCls = env->FindClass("android/app/Dialog");
                    jmethodID isShowingMid = env->GetMethodID(dialogCls, "isShowing", "()Z");
                    jmethodID showMid = env->GetMethodID(dialogCls, "show", "()V");
                    jmethodID dismissMid = env->GetMethodID(dialogCls, "dismiss", "()V");

                    bool showing = env->CallBooleanMethod(s_dialog, isShowingMid) == JNI_TRUE;
                    if (showing) {
                        env->CallVoidMethod(s_dialog, dismissMid);
                        s_menuVisible.store(false);
                        if (Config::Current.show_floating_badge.load()) {
                            ArmIdleBadgeTimer();
                        } else {
                            DisarmActiveTimer();
                        }
                        Logger::Log("[AndroidGUI] Dismissed DaringTact menu dialog on Main UI Thread.");
                    } else {
                        SyncControlsFromConfig(env);
                        env->CallVoidMethod(s_dialog, showMid);
                        s_menuVisible.store(true);
                        ArmActiveTimer();
                        Logger::Log("[AndroidGUI] Displayed compact 3-tab DaringTact menu on Main UI Thread!");
                    }
                }
            }

            if (s_menuVisible.load()) {
                PollDialogInteractions(env, activity);
            }

            env->DeleteLocalRef(activity);
        }

        CheckAndLogJniException(env, "OnMainLooperEvent");
        env->PopLocalFrame(nullptr);
        return 1; // Keep callback registered on Main Looper
    }

    // ------------------------------------------------------------------------
    // Public API
    // ------------------------------------------------------------------------
    void Init(JavaVM* vm) {
        if (vm) {
            OtaUpdater::SetJavaVM(vm);
        }
        if (s_initialized.exchange(true)) return;

        OtaUpdater::Init();

        JavaVM* curVm = vm ? vm : OtaUpdater::GetJavaVM();
        JNIEnv* env = nullptr;
        bool attachedHere = false;
        if (curVm) {
            jint res = curVm->GetEnv((void**)&env, JNI_VERSION_1_6);
            if (res == JNI_EDETACHED) {
                if (curVm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                    attachedHere = true;
                }
            }
        }

        if (env) {
            bool isMain = IsCurrentThreadMain(env);
            Logger::Log(isMain ? "[AndroidGUI] Init called on Android Main UI Thread." : "[AndroidGUI] Init called on worker thread.");
        }

        // Create non-blocking eventfd for zero-polling wakeup from any thread
        s_mainEventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        s_activeTimerFd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);

        // Capture Android Main Looper strictly and register eventfd
        s_mainLooper = nullptr;
        if (env) {
            if (IsCurrentThreadMain(env)) {
                s_mainLooper = ALooper_forThread();
            }
            if (!s_mainLooper) {
                s_mainLooper = GetMainALooper(env);
            }
        }
        if (!s_mainLooper) {
            s_mainLooper = ALooper_forThread();
        }

        if (s_mainLooper) {
            ALooper_acquire(s_mainLooper);
            if (s_mainEventFd >= 0) {
                ALooper_addFd(s_mainLooper, s_mainEventFd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, OnMainLooperEvent, nullptr);
            }
            if (s_activeTimerFd >= 0) {
                ALooper_addFd(s_mainLooper, s_activeTimerFd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, OnActiveTimerEvent, nullptr);
                if (Config::Current.show_floating_badge.load()) {
                    ArmIdleBadgeTimer();
                }
            }
            Logger::Log("[AndroidGUI] Main UI Thread EventFD dispatching initialized (Zero background looper thread).");
        } else {
            Logger::Log("[AndroidGUI] Warning: Failed to acquire Main Looper in Init()!");
        }

        if (attachedHere && curVm) {
            curVm->DetachCurrentThread();
        }
    }

    void ToggleMenu() {
        s_requestToggle.store(true);
        if (s_mainEventFd >= 0) {
            uint64_t val = 1;
            write(s_mainEventFd, &val, sizeof(val));
        }
        if (s_mainLooper) {
            ALooper_wake(s_mainLooper);
        }
    }

    bool IsMenuOpen() {
        return s_menuVisible.load();
    }

} // namespace AndroidGUI

// Native constructor: captures Main Looper during initial dlopen / JNI_OnLoad
__attribute__((constructor)) static void AndroidGuiEarlyInit() {
    if (!AndroidGUI::s_mainLooper) {
        ALooper* looper = ALooper_forThread();
        if (looper) {
            AndroidGUI::s_mainLooper = looper;
            ALooper_acquire(looper);
        }
    }
}

#endif // __ANDROID__
