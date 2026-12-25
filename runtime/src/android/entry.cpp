#include "core/config.h"
#include "core/logger.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "hooks/bundle_hook.h"
#include "hooks/db_hook.h"
#include "hooks/graphics_hook.h"
#include "hooks/story_hook.h"
#include "hooks/texture_hook.h"
#include "hooks/ui_hook.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <jni.h>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

constexpr const char* kFallbackInternalLog =
    "/data/data/jp.co.cygames.princessconnectredive/files/eris.log";
constexpr const char* kBootstrapClassName =
    "dev/imaterial/cornelia/eris/bridge/ErisBootstrap";

using Il2CppInitFn = void* (*)(const char* domainName);
Il2CppInitFn o_il2cpp_init = nullptr;

std::once_flag g_storageOnce;
std::atomic<bool> g_storageBootstrapped{false};
std::atomic<bool> g_jniOnLoadSeen{false};
std::atomic<bool> g_awaitingJavaPaths{false};
std::atomic<bool> g_waitThreadStarted{false};
std::atomic<bool> g_hooksInitialized{false};
std::atomic<void*> g_il2cppHandle{nullptr};

std::mutex g_statusMutex;
std::string g_statusJson;

std::string JStringToStdString(JNIEnv* env, jstring jstr) {
    if (!env || !jstr) return "";
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    if (!chars) return "";
    std::string out(chars);
    env->ReleaseStringUTFChars(jstr, chars);
    return out;
}

void EnsureStorageBootstrapped(const char* trigger) {
    std::call_once(g_storageOnce, [trigger]() {
        const std::string modDir = eris::config::ResolveModDirectory();
        eris::log::InitFile(modDir, kFallbackInternalLog);
        eris::config::Load();
        eris::log::Info("[Boot] Storage initialized via '%s' at '%s'.", trigger, modDir.c_str());

        eris::data::TranslationStore::Instance().StartAsyncLoad(modDir);
        g_storageBootstrapped.store(true, std::memory_order_release);
    });
}

void InitializeRuntime() {
    if (g_hooksInitialized.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    EnsureStorageBootstrapped("il2cpp_init");

    void* handle = g_il2cppHandle.load(std::memory_order_acquire);
    if (!handle) {
        handle = dlopen("libil2cpp.so", RTLD_NOLOAD);
        if (handle) {
            g_il2cppHandle.store(handle, std::memory_order_release);
        }
    }
    if (!handle) {
        eris::log::Error("[Boot] libil2cpp.so handle unavailable; aborting initialization.");
        return;
    }

    if (!eris::il2cpp::api::Init(handle)) {
        return;
    }

    // Ensure metadata + hooks see initialized dictionaries without racing PackThread.
    eris::data::TranslationStore::Instance().WaitForLoad();
    eris::il2cpp::metadata::ResolveAll();
    eris::hook::Init();

    eris::hooks::db::Install();
    eris::hooks::ui::Install();
    eris::hooks::story::Install();
    eris::hooks::texture::Install();
    eris::hooks::bundle::Install();
    eris::hooks::graphics::Install();

    eris::log::Info("[Boot] Runtime ready (backend=%s, hooks=%zu).",
                    eris::hook::BackendName(), eris::hook::InstalledCount());
}

void* Hook_il2cpp_init(const char* domainName) {
    eris::log::Info("[Boot] Hook_il2cpp_init(%s)", domainName ? domainName : "(null)");
    void* domain = o_il2cpp_init ? o_il2cpp_init(domainName) : nullptr;
    InitializeRuntime();
    return domain;
}

void WaitWorkerLoop() {
    // Grace window for JNI_OnLoad (pure dlopen/Zygisk) or post-load nativeConfigurePaths().
    usleep(50 * 1000);  // 50 ms
    if (!g_jniOnLoadSeen.load(std::memory_order_acquire)) {
        EnsureStorageBootstrapped("dlopen-grace");
    } else if (g_awaitingJavaPaths.load(std::memory_order_acquire)) {
        for (int i = 0; i < 10 && !g_storageBootstrapped.load(std::memory_order_acquire); ++i) {
            usleep(20 * 1000);  // up to +200 ms (250 ms total)
        }
        if (!g_storageBootstrapped.load(std::memory_order_acquire)) {
            EnsureStorageBootstrapped("java-paths-timeout");
        }
    }

    // Bounded libil2cpp.so poller (5ms -> 20ms backoff, 60s total cap).
    constexpr int64_t kMaxWaitMs = 60 * 1000;
    int64_t elapsedMs = 0;
    int delayMs = 5;
    void* handle = nullptr;

    while (elapsedMs < kMaxWaitMs) {
        handle = dlopen("libil2cpp.so", RTLD_NOLOAD);
        if (handle) break;
        usleep(static_cast<useconds_t>(delayMs * 1000));
        elapsedMs += delayMs;
        if (delayMs < 20) delayMs = 20;
    }

    if (!handle) {
        eris::log::Error("[Boot] Timed out waiting for libil2cpp.so after 60s.");
        return;
    }

    g_il2cppHandle.store(handle, std::memory_order_release);
    eris::log::Info("[Boot] Detected libil2cpp.so @ %p.", handle);

    void* pInit = dlsym(handle, "il2cpp_init");
    if (pInit) {
        eris::hook::Init();
        if (eris::hook::Install(pInit, reinterpret_cast<void*>(&Hook_il2cpp_init),
                                reinterpret_cast<void**>(&o_il2cpp_init), "il2cpp_init")) {
            // Safety fallback in case il2cpp_init already executed before the hook attached.
            usleep(5000 * 1000);
            if (!g_hooksInitialized.load(std::memory_order_acquire)) {
                eris::log::Warn("[Boot] il2cpp_init hook did not fire within 5s; running fallback init.");
                InitializeRuntime();
            }
            return;
        }
    }

    eris::log::Warn("[Boot] il2cpp_init symbol unavailable or unhookable; waiting 5s before fallback init.");
    usleep(5000 * 1000);
    InitializeRuntime();
}

void StartWaitThreadOnce() {
    if (g_waitThreadStarted.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    std::thread(WaitWorkerLoop).detach();
}

void JNICALL NativeConfigurePaths(JNIEnv* env, jclass /*clazz*/, jstring primaryDir, jstring fallbackDir) {
    const std::string primary = JStringToStdString(env, primaryDir);
    const std::string fallback = JStringToStdString(env, fallbackDir);
    if (!g_storageBootstrapped.load(std::memory_order_acquire)) {
        eris::config::SetPreferredPaths(primary, fallback);
        EnsureStorageBootstrapped("jni-nativeConfigurePaths");
    } else {
        eris::log::Warn("[Boot] nativeConfigurePaths called after storage bootstrap already completed.");
    }
}

bool ReadStaticStringField(JNIEnv* env, jclass cls, const char* fieldName, std::string& out) {
    jfieldID fid = env->GetStaticFieldID(cls, fieldName, "Ljava/lang/String;");
    if (!fid) {
        env->ExceptionClear();
        return false;
    }
    auto* jval = static_cast<jstring>(env->GetStaticObjectField(cls, fid));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    if (!jval) return false;
    out = JStringToStdString(env, jval);
    env->DeleteLocalRef(jval);
    return !out.empty();
}

}  // namespace

// Native constructor: NEVER touches disk or opens eris.log (zero race with JNI_OnLoad).
__attribute__((constructor)) static void ErisConstructor() {
    eris::log::Info("[Boot] liberis.so constructor (v%s) — starting libil2cpp waiter.", ERIS_RUNTIME_VERSION);
    StartWaitThreadOnce();
}

extern "C" __attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM* vm, void* /*reserved*/) {
    g_jniOnLoadSeen.store(true, std::memory_order_release);
    eris::log::Info("[Boot] JNI_OnLoad triggered.");

    StartWaitThreadOnce();

    JNIEnv* env = nullptr;
    if (!vm || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        EnsureStorageBootstrapped("jni-no-env");
        return JNI_VERSION_1_6;
    }

    jclass bootstrapCls = env->FindClass(kBootstrapClassName);
    if (!bootstrapCls) {
        env->ExceptionClear();
        // Loaded via Java without ErisBootstrap — bootstrap immediately with POSIX fallbacks.
        EnsureStorageBootstrapped("jni-no-bootstrap-class");
        return JNI_VERSION_1_6;
    }

    // Register optional post-load nativeConfigurePaths(String, String) callback.
    JNINativeMethod methods[] = {
        {const_cast<char*>("nativeConfigurePaths"),
         const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;)V"),
         reinterpret_cast<void*>(&NativeConfigurePaths)},
    };
    if (env->RegisterNatives(bootstrapCls, methods, 1) != 0) {
        env->ExceptionClear();
        eris::log::Warn("[Boot] Failed to register ErisBootstrap.nativeConfigurePaths.");
    }

    // Preferred zero-race contract: ErisApplication populates static sPrimaryDir/sFallbackDir
    // BEFORE calling System.loadLibrary("eris").
    std::string primary;
    std::string fallback;
    const bool hasPrimary = ReadStaticStringField(env, bootstrapCls, "sPrimaryDir", primary);
    const bool hasFallback = ReadStaticStringField(env, bootstrapCls, "sFallbackDir", fallback);
    env->DeleteLocalRef(bootstrapCls);

    if (hasPrimary || hasFallback) {
        eris::config::SetPreferredPaths(primary, fallback);
        EnsureStorageBootstrapped("jni-static-fields");
    } else {
        // Wait briefly for post-load nativeConfigurePaths() call (250 ms cap in WaitWorkerLoop).
        g_awaitingJavaPaths.store(true, std::memory_order_release);
    }

    return JNI_VERSION_1_6;
}

extern "C" __attribute__((visibility("default")))
void eris_configure_paths(const char* primary_dir, const char* fallback_dir) {
    if (g_storageBootstrapped.load(std::memory_order_acquire)) {
        eris::log::Warn("[Boot] eris_configure_paths called after storage bootstrap completed.");
        return;
    }
    eris::config::SetPreferredPaths(primary_dir ? primary_dir : "",
                                    fallback_dir ? fallback_dir : "");
    EnsureStorageBootstrapped("c-api");
}

extern "C" __attribute__((visibility("default")))
const char* eris_get_version() {
    return ERIS_RUNTIME_VERSION;
}

extern "C" __attribute__((visibility("default")))
const char* eris_get_status_json() {
    const auto apiSummary = eris::il2cpp::api::GetInitSummary();
    const auto& layout = eris::il2cpp::metadata::Layout();
    const auto& store = eris::data::TranslationStore::Instance();

    char buf[512];
    std::snprintf(
        buf, sizeof(buf),
        "{\"version\":\"%s\",\"storage_ready\":%s,\"hooks_ready\":%s,\"hooks_installed\":%zu,"
        "\"pack_loaded\":%s,\"il2cpp_symbols\":\"%zu/%zu\",\"il2cpp_required_missing\":%zu,"
        "\"metadata_fields\":\"%zu/%zu\",\"master_entries\":%zu,\"const_text\":%zu,"
        "\"ui_paths\":%zu,\"stories_indexed\":%zu,\"bundle_keys\":%zu}",
        ERIS_RUNTIME_VERSION,
        g_storageBootstrapped.load(std::memory_order_acquire) ? "true" : "false",
        g_hooksInitialized.load(std::memory_order_acquire) ? "true" : "false",
        eris::hook::InstalledCount(),
        store.IsLoaded() ? "true" : "false",
        apiSummary.resolved, apiSummary.total, apiSummary.required_missing,
        layout.resolvedFields, layout.totalFields,
        store.MasterEntryCount(), store.ConstTextCount(),
        store.UIPathEntryCount(), store.IndexedStoryCount(), store.BundleKeyCount());

    std::lock_guard<std::mutex> lock(g_statusMutex);
    g_statusJson = buf;
    return g_statusJson.c_str();
}
