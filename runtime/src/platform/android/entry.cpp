#include "core/boot_policy.h"
#include "core/config.h"
#include "core/logger.h"
#include "data/translation_store.h"
#include "hook/hook_engine.h"
#include "hooks/bundle_hook.h"
#include "hooks/db_hook.h"
#include "hooks/graphics_hook.h"
#include "hooks/monster_probe.h"
#include "hooks/skill_detail_hook.h"
#include "hooks/story_hook.h"
#include "hooks/texture_hook.h"
#include "unity/texture_manager.h"
#include "core/utf.h"
#include "hooks/ui_hook.h"
#include "il2cpp/il2cpp_api.h"
#include "il2cpp/metadata_resolver.h"
#include "platform/services.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fstream>
#include <jni.h>
#include <link.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {

constexpr const char* kFallbackInternalLog =
    "/data/data/jp.co.cygames.princessconnectredive/files/eris.log";
constexpr const char* kBootstrapClassName =
    "dev/imaterial/cornelia/eris/bridge/ErisBootstrap";

using Il2CppInitFn = void* (*)(const char* domainName);
using Il2CppInitUtf16Fn = void* (*)(const char16_t* domainName);
using Il2CppGetCorlibFn = const eris::il2cpp::Il2CppImage* (*)();
Il2CppInitFn o_il2cpp_init = nullptr;
Il2CppInitUtf16Fn o_il2cpp_init_utf16 = nullptr;

std::once_flag g_storageOnce;
std::atomic<bool> g_storageBootstrapped{false};
std::atomic<bool> g_jniOnLoadSeen{false};
std::atomic<bool> g_awaitingJavaPaths{false};
std::atomic<bool> g_waitThreadStarted{false};
std::atomic<bool> g_il2cppInitEntered{false};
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

#if defined(__aarch64__)
// JP 330 QA only. Match a GNU build-id note in a readable load segment of the
// actual loaded image (including APK-backed mappings). Never select hooks by RVA.
bool IsDetailBuild() {
    return dl_iterate_phdr([](dl_phdr_info* info, size_t, void*) {
        if (!info->dlpi_name) return 0;
        const char* base = std::strrchr(info->dlpi_name, '/');
        if (std::strcmp(base ? base + 1 : info->dlpi_name, "libil2cpp.so")) return 0;
        // ELF64 little endian, namesz=4, descsz=20, NT_GNU_BUILD_ID.
        constexpr unsigned char id[] = {
            4,0,0,0, 20,0,0,0, 3,0,0,0, 'G','N','U',0,
            0xff,0xab,0x83,0x2d,0xe0,0x70,0xe0,0xb9,0xcc,0xf8,
            0xbb,0xf0,0xe8,0xdc,0x7c,0x8a,0x71,0xce,0x97,0x03};
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const auto& note = info->dlpi_phdr[i];
            if (note.p_type != PT_NOTE || note.p_filesz > 65536) continue;
            for (int j = 0; j < info->dlpi_phnum; ++j) {
                const auto& seg = info->dlpi_phdr[j];
                if (seg.p_type != PT_LOAD || !(seg.p_flags & PF_R) || note.p_vaddr < seg.p_vaddr ||
                    note.p_filesz > seg.p_memsz || note.p_vaddr - seg.p_vaddr > seg.p_memsz - note.p_filesz) continue;
                auto p = reinterpret_cast<const unsigned char*>(info->dlpi_addr + note.p_vaddr);
                for (size_t n = 0; n + sizeof(id) <= note.p_filesz; n += 4) {
                    if (!std::memcmp(p + n, id, sizeof(id))) return 1;
                }
            }
        }
        return 0;
    }, nullptr) == 1;
}
#endif

struct ScopedIl2CppThread {
    eris::il2cpp::Il2CppThread* attached = nullptr;

    explicit ScopedIl2CppThread(bool needAttach) {
        if (!needAttach) return;
        const bool alreadyAttached =
            eris::il2cpp::api::il2cpp_thread_current &&
            eris::il2cpp::api::il2cpp_thread_current() != nullptr;
        if (!alreadyAttached) {
            attached = eris::il2cpp::api::AttachCurrentThread();
        }
    }

    ~ScopedIl2CppThread() {
        if (attached) {
            eris::il2cpp::api::DetachCurrentThread(attached);
        }
    }
};

void InitializeRuntime(bool onUnityMain) {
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

    ScopedIl2CppThread threadGuard(!onUnityMain);

    // Ensure metadata + hooks see initialized dictionaries without racing PackThread.
    eris::data::TranslationStore::Instance().WaitForLoad();
    eris::il2cpp::metadata::ResolveAll();
    eris::hook::Init();

#if defined(__aarch64__)
    const std::string tracePath = eris::config::GetModDirectory() + "/monster_detail.trace";
    struct stat traceFile{};
    const bool diagnostics = eris::log::GetLevel() == eris::log::Level::Debug &&
        stat(tracePath.c_str(), &traceFile) == 0 && S_ISREG(traceFile.st_mode);
    const bool verifiedDetail = IsDetailBuild();
    if (verifiedDetail) eris::hooks::skill::Install();
    if (diagnostics || eris::config::Snapshot().monster.enabled) {
        if (verifiedDetail) {
            std::string traceText;
            if (diagnostics) {
                std::ifstream in(tracePath, std::ios::binary);
                char buf[4096];
                in.read(buf, sizeof(buf));
                traceText.assign(buf, static_cast<size_t>(in.gcount()));
            }
            eris::hooks::monster::InstallProbe(traceText, diagnostics);
        } else {
            eris::log::Warn("[Monster] JP 330 build ID not verified. Monster Details disabled.");
        }
    }
#endif
    eris::hooks::db::Install();
    eris::hooks::ui::Install();
    eris::hooks::story::Install();
    if (onUnityMain) eris::hooks::texture::MarkMainThread();
    eris::hooks::texture::Install();
    eris::hooks::bundle::Install();
    eris::hooks::graphics::Install(onUnityMain);

    eris::log::Info("[Boot] Runtime ready (backend=%s, hooks=%zu, path=%s).",
                    eris::hook::BackendName(), eris::hook::InstalledCount(),
                    onUnityMain ? "il2cpp_init" : "late-fallback");
}

void* Hook_il2cpp_init(const char* domainName) {
    g_il2cppInitEntered.store(true, std::memory_order_release);
    eris::log::Info("[Boot] Hook_il2cpp_init(%s)", domainName ? domainName : "(null)");
    void* domain = o_il2cpp_init ? o_il2cpp_init(domainName) : nullptr;
    InitializeRuntime(/*onUnityMain=*/true);
    return domain;
}

void* Hook_il2cpp_init_utf16(const char16_t* domainName) {
    g_il2cppInitEntered.store(true, std::memory_order_release);
    eris::log::Info("[Boot] Hook_il2cpp_init_utf16()");
    void* domain = o_il2cpp_init_utf16 ? o_il2cpp_init_utf16(domainName) : nullptr;
    InitializeRuntime(/*onUnityMain=*/true);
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

    void* pInit = eris::platform::FindSymbol(handle, "il2cpp_init");
    void* pInitUtf16 = eris::platform::FindSymbol(handle, "il2cpp_init_utf16");
    auto pGetCorlib = reinterpret_cast<Il2CppGetCorlibFn>(
        eris::platform::FindSymbol(handle, "il2cpp_get_corlib"));

    bool initHooked = false;
    if (pInit || pInitUtf16) {
        eris::hook::Init();
        if (pInit) {
            initHooked = eris::hook::Install(
                pInit, reinterpret_cast<void*>(&Hook_il2cpp_init),
                reinterpret_cast<void**>(&o_il2cpp_init), "il2cpp_init") || initHooked;
        }
        if (pInitUtf16 && pInitUtf16 != pInit) {
            initHooked = eris::hook::Install(
                pInitUtf16, reinterpret_cast<void*>(&Hook_il2cpp_init_utf16),
                reinterpret_cast<void**>(&o_il2cpp_init_utf16), "il2cpp_init_utf16") || initHooked;
        }
    }

    if (!initHooked) {
        eris::log::Warn("[Boot] il2cpp_init symbol unavailable or unhookable; waiting for VM corlib readiness.");
    }

    eris::boot::FallbackPollState poll;
    poll.hookInstalled = initHooked;
    poll.hasCorlibProbe = (pGetCorlib != nullptr);

    constexpr int64_t kPollStepMs = 250;
    int64_t stepMs = 0;
    while (true) {
        const bool entered = g_il2cppInitEntered.load(std::memory_order_acquire);
        const bool ready = g_hooksInitialized.load(std::memory_order_acquire);
        const bool corlibReady = pGetCorlib && (pGetCorlib() != nullptr);

        const auto action = poll.Step(stepMs, entered, ready, corlibReady);
        if (action == eris::boot::FallbackAction::GiveUpToHook) {
            if (!entered && !ready) {
                if (!poll.hasCorlibProbe) {
                    eris::log::Warn("[Boot] il2cpp_get_corlib unavailable; relying solely on il2cpp_init hook.");
                } else {
                    eris::log::Info("[Boot] Wait worker exiting after 60s without VM init; il2cpp_init hook remains active.");
                }
            }
            return;
        }
        if (action == eris::boot::FallbackAction::RunFallback) {
            if (!g_il2cppInitEntered.load(std::memory_order_acquire) &&
                !g_hooksInitialized.load(std::memory_order_acquire)) {
                eris::log::Warn("[Boot] Detected already-initialized IL2CPP VM (late attach); running safe fallback init.");
                InitializeRuntime(/*onUnityMain=*/false);
            }
            return;
        }
        if (poll.ShouldLogSlowBoot()) {
            eris::log::Info("[Boot] il2cpp_init not yet invoked at 5s; continuing to wait for hook.");
        }

        usleep(static_cast<useconds_t>(kPollStepMs * 1000));
        stepMs = kPollStepMs;
    }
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

JavaVM* fetchVm = nullptr;
jclass fetchClass = nullptr;
jmethodID requestMethod = nullptr;

void JNICALL AssetReady(JNIEnv* env, jclass, jstring sha) {
    if (sha) eris::hooks::texture::Ready(JStringToStdString(env,sha));
}

bool RequestAsset(const std::string& prefix, const eris::data::ImageAsset& image) {
    JNIEnv* env=nullptr;
    if (!fetchVm || !fetchClass || !requestMethod) return false;
    auto status=fetchVm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6);
    bool attach=status==JNI_EDETACHED;
    if (attach && fetchVm->AttachCurrentThread(&env,nullptr)!=JNI_OK) return false;
    if (!env) return false;
    bool accepted=false;
    if (env->PushLocalFrame(8)==0) {
        auto string=[&](const std::string& s)->jstring {
            if (env->ExceptionCheck()) return nullptr;
            auto u=eris::utf::Utf8ToUtf16(s);
            return env->NewString(reinterpret_cast<const jchar*>(u.data()),static_cast<jsize>(u.size()));
        };
        auto dir=string(eris::config::GetTranslationsDirectory());
        auto repo=string(prefix), path=string(image.path), sha=string(image.sha);
        if (dir && repo && path && sha)
            accepted=env->CallStaticBooleanMethod(fetchClass,requestMethod,dir,repo,path,sha,image.size);
        env->PopLocalFrame(nullptr);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); accepted=false; }
    if (attach) fetchVm->DetachCurrentThread();
    return accepted;
}

void BindAssets(JNIEnv* env, JavaVM* vm) {
    auto cls=env->FindClass("dev/imaterial/cornelia/eris/bridge/ErisAssetFetcher");
    JNINativeMethod ready{const_cast<char*>("nativeReady"),const_cast<char*>("(Ljava/lang/String;)V"),
                          reinterpret_cast<void*>(&AssetReady)};
    if (cls && env->RegisterNatives(cls,&ready,1)==0) {
        requestMethod=env->GetStaticMethodID(cls,"request",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)Z");
        if (requestMethod) fetchClass=static_cast<jclass>(env->NewGlobalRef(cls));
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (cls) env->DeleteLocalRef(cls);
    if (fetchClass) {
        fetchVm=vm;
        eris::unity::textures::SetFetcher(&RequestAsset);
    } else eris::log::Warn("[Texture] Remote bridge unavailable, using local files");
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

    BindAssets(env, vm);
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
