#include "ota_updater.h"
#include "config.h"
#include "json_utils.h"
#include "logger.h"

#include <fstream>
#include <sstream>
#include <mutex>
#include <thread>
#include <atomic>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#elif defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace OtaUpdater {
    static std::mutex s_statusMutex;
    static std::string s_statusMessage = "Ready. Tap Check for Patch Updates to check for a new release.";
    static std::string s_installedVersion = "Local Pack";
    static std::string s_remoteVersion;
    static std::atomic<bool> s_updateAvailable{ false };
    static std::atomic<bool> s_isBusy{ false };
    static std::atomic<int> s_progressPct{ 0 };

#ifdef __ANDROID__
    static std::atomic<JavaVM*> s_javaVM{ nullptr };

    void SetJavaVM(JavaVM* vm) {
        if (vm) s_javaVM.store(vm);
    }

    JavaVM* GetJavaVM() {
        JavaVM* vm = s_javaVM.load();
        if (vm) return vm;

        typedef jint (*JNI_GetCreatedJavaVMsFn)(JavaVM**, jsize, jsize*);
        JNI_GetCreatedJavaVMsFn fn = (JNI_GetCreatedJavaVMsFn)dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs");
        if (fn) {
            JavaVM* vms[2] = { nullptr, nullptr };
            jsize count = 0;
            if (fn(vms, 2, &count) == JNI_OK && count > 0 && vms[0]) {
                s_javaVM.store(vms[0]);
                return vms[0];
            }
        }
        return nullptr;
    }
#endif

    static void SetStatus(const std::string& msg) {
        {
            std::lock_guard<std::mutex> lock(s_statusMutex);
            s_statusMessage = msg;
        }
        Logger::Log(("[UpdateNotifier] " + msg).c_str());
    }

    std::string GetInstalledVersion() {
        std::lock_guard<std::mutex> lock(s_statusMutex);
        return s_installedVersion;
    }

    std::string GetInstalledCommit() {
        return GetInstalledVersion();
    }

    std::string GetRemoteVersion() {
        std::lock_guard<std::mutex> lock(s_statusMutex);
        return s_remoteVersion;
    }

    bool IsUpdateAvailable() {
        return s_updateAvailable.load();
    }

    std::string GetStatusMessage() {
        std::lock_guard<std::mutex> lock(s_statusMutex);
        return s_statusMessage;
    }

    bool IsBusy() {
        return s_isBusy.load();
    }

    int GetSyncProgressPercent() {
        return s_progressPct.load();
    }

    void Init() {
        std::string transDir = Config::GetModDirectory() + "/translations";
        std::string versionJsonPath = transDir + "/version.json";
        std::string content;
        std::string err;
        JsonUtils::LoadStatus st = JsonUtils::LoadValidatedJsonFile(versionJsonPath, content, &err, '{');
        if (st == JsonUtils::LoadStatus::Invalid) {
            Log("[JsonLinter] Rejected malformed JSON '%s': %s\n", versionJsonPath.c_str(), err.c_str());
        } else if (st == JsonUtils::LoadStatus::Ok) {
            std::string patchVer = JsonUtils::ExtractStringField(content, "patch_version");
            std::string retlCommit = JsonUtils::ExtractStringField(content, "retl_commit");
            std::string ver = !patchVer.empty() ? patchVer : retlCommit;
            if (!ver.empty()) {
                {
                    std::lock_guard<std::mutex> lock(s_statusMutex);
                    s_installedVersion = ver;
                }
                SetStatus("Installed Patch Version: " + ver);
                return;
            }
        }

        std::ifstream txtFile(transDir + "/version.txt");
        if (txtFile.is_open()) {
            std::string ver;
            std::getline(txtFile, ver);
            while (!ver.empty() && (ver.back() == '\r' || ver.back() == '\n' || ver.back() == ' ')) {
                ver.pop_back();
            }
            if (!ver.empty()) {
                {
                    std::lock_guard<std::mutex> lock(s_statusMutex);
                    s_installedVersion = ver;
                }
                SetStatus("Installed Patch Version: " + ver);
            }
        }
    }

#ifdef __ANDROID__
    struct JniThreadScope {
        JavaVM* vm = nullptr;
        JNIEnv* env = nullptr;
        bool attached = false;

        JniThreadScope() {
            vm = GetJavaVM();
            if (!vm) return;
            jint res = vm->GetEnv((void**)&env, JNI_VERSION_1_6);
            if (res == JNI_EDETACHED) {
                if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                    attached = true;
                }
            }
            if (env) {
                env->PushLocalFrame(64);
            }
        }

        ~JniThreadScope() {
            if (env) {
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                }
                env->PopLocalFrame(nullptr);
            }
            if (attached && vm) {
                vm->DetachCurrentThread();
            }
        }
    };

    static bool PerformHttpGet(const std::string& urlStr, int& outStatus, std::string& outBody) {
        JniThreadScope scope;
        JNIEnv* env = scope.env;
        if (!env) {
            outStatus = -1;
            return false;
        }

        jclass urlCls = env->FindClass("java/net/URL");
        jclass httpCls = env->FindClass("java/net/HttpURLConnection");
        jclass inputStreamCls = env->FindClass("java/io/InputStream");
        if (!urlCls || !httpCls || !inputStreamCls) return false;

        jmethodID urlCtor = env->GetMethodID(urlCls, "<init>", "(Ljava/lang/String;)V");
        jmethodID openConnMid = env->GetMethodID(urlCls, "openConnection", "()Ljava/net/URLConnection;");
        jmethodID setReqMethodMid = env->GetMethodID(httpCls, "setRequestMethod", "(Ljava/lang/String;)V");
        jmethodID setReqPropMid = env->GetMethodID(httpCls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
        jmethodID setConnTimeoutMid = env->GetMethodID(httpCls, "setConnectTimeout", "(I)V");
        jmethodID setReadTimeoutMid = env->GetMethodID(httpCls, "setReadTimeout", "(I)V");
        jmethodID setFollowRedirMid = env->GetMethodID(httpCls, "setInstanceFollowRedirects", "(Z)V");
        jmethodID getRespCodeMid = env->GetMethodID(httpCls, "getResponseCode", "()I");
        jmethodID getInputStreamMid = env->GetMethodID(httpCls, "getInputStream", "()Ljava/io/InputStream;");
        jmethodID disconnectMid = env->GetMethodID(httpCls, "disconnect", "()V");
        jmethodID isReadMid = env->GetMethodID(inputStreamCls, "read", "([B)I");
        jmethodID isCloseMid = env->GetMethodID(inputStreamCls, "close", "()V");

        jstring jUrlStr = env->NewStringUTF(urlStr.c_str());
        jobject urlObj = env->NewObject(urlCls, urlCtor, jUrlStr);
        if (env->ExceptionCheck() || !urlObj) {
            env->ExceptionClear();
            return false;
        }

        jobject connObj = env->CallObjectMethod(urlObj, openConnMid);
        if (env->ExceptionCheck() || !connObj) {
            env->ExceptionClear();
            return false;
        }

        env->CallVoidMethod(connObj, setConnTimeoutMid, 10000);
        env->CallVoidMethod(connObj, setReadTimeoutMid, 15000);
        env->CallVoidMethod(connObj, setFollowRedirMid, JNI_TRUE);

        jstring jMethod = env->NewStringUTF("GET");
        env->CallVoidMethod(connObj, setReqMethodMid, jMethod);

        jstring jk = env->NewStringUTF("User-Agent");
        jstring jv = env->NewStringUTF("DaringTact-UpdateNotifier/1.0");
        env->CallVoidMethod(connObj, setReqPropMid, jk, jv);

        outStatus = env->CallIntMethod(connObj, getRespCodeMid);
        if (env->ExceptionCheck() || outStatus < 200 || outStatus >= 300) {
            env->ExceptionClear();
            env->CallVoidMethod(connObj, disconnectMid);
            return false;
        }

        jobject isObj = env->CallObjectMethod(connObj, getInputStreamMid);
        if (env->ExceptionCheck() || !isObj) {
            env->ExceptionClear();
            env->CallVoidMethod(connObj, disconnectMid);
            return false;
        }

        jbyteArray bufArray = env->NewByteArray(4096);
        outBody.clear();
        while (true) {
            jint bytesRead = env->CallIntMethod(isObj, isReadMid, bufArray);
            if (env->ExceptionCheck() || bytesRead <= 0) {
                env->ExceptionClear();
                break;
            }
            jbyte* bytes = env->GetByteArrayElements(bufArray, nullptr);
            if (bytes) {
                outBody.append(reinterpret_cast<const char*>(bytes), static_cast<size_t>(bytesRead));
                env->ReleaseByteArrayElements(bufArray, bytes, JNI_ABORT);
            }
        }

        env->CallVoidMethod(isObj, isCloseMid);
        env->CallVoidMethod(connObj, disconnectMid);
        return true;
    }
#elif defined(_WIN32)
    static bool PerformHttpGet(const std::string& urlStr, int& outStatus, std::string& outBody) {
        outStatus = -1;
        outBody.clear();

        int wlen = MultiByteToWideChar(CP_UTF8, 0, urlStr.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return false;
        std::wstring wurl(wlen - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, urlStr.c_str(), -1, &wurl[0], wlen);

        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256] = {};
        wchar_t pathBuf[2048] = {};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = 255;
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = 2047;

        if (!WinHttpCrackUrl(wurl.c_str(), (DWORD)wurl.size(), 0, &uc)) return false;

        HINTERNET hSession = WinHttpOpen(L"DaringTact-UpdateNotifier/1.0",
                                         WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                         WINHTTP_NO_PROXY_NAME,
                                         WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return false;

        HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
        if (!hConnect) {
            WinHttpCloseHandle(hSession);
            return false;
        }

        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf,
                                                nullptr, WINHTTP_NO_REFERER,
                                                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        bool ok = false;
        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
                outStatus = (int)statusCode;
            }
            if (outStatus >= 200 && outStatus < 300) {
                DWORD dwSize = 0;
                while (WinHttpQueryDataAvailable(hRequest, &dwSize) && dwSize > 0) {
                    std::string chunk(dwSize, '\0');
                    DWORD dwRead = 0;
                    if (WinHttpReadData(hRequest, &chunk[0], dwSize, &dwRead) && dwRead > 0) {
                        outBody.append(chunk.data(), dwRead);
                    } else {
                        break;
                    }
                }
                ok = true;
            }
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return ok;
    }
#else
    static bool PerformHttpGet(const std::string&, int& outStatus, std::string&) {
        outStatus = -1;
        return false;
    }
#endif

    void CheckForPatchUpdateAsync() {
        bool expected = false;
        if (!s_isBusy.compare_exchange_strong(expected, true)) {
            return;
        }

        std::thread([]() {
            Init();
            s_progressPct.store(30);
            SetStatus("Checking for new DaringTact patch & translation release...");

            int httpStatus = 0;
            std::string body;
            const std::string versionUrl = "https://raw.githubusercontent.com/HachiFridge/DaringTact/main/translations/version.json";
            bool ok = PerformHttpGet(versionUrl, httpStatus, body);

            std::string remoteVer;
            if (ok && httpStatus == 200 && !body.empty()) {
                JsonUtils::ValidationResult vr;
                if (JsonUtils::ValidateJson(body, &vr, '{')) {
                    remoteVer = JsonUtils::ExtractStringField(body, "patch_version");
                    if (remoteVer.empty()) {
                        remoteVer = JsonUtils::ExtractStringField(body, "retl_commit");
                    }
                } else {
                    Log("[JsonLinter] Rejected malformed HTTP JSON from '%s': %s\n", versionUrl.c_str(), vr.FormatError().c_str());
                }
            } else {
                // Fallback to GitHub latest release tag check
                const std::string releaseUrl = "https://api.github.com/repos/HachiFridge/DaringTact/releases/latest";
                if (PerformHttpGet(releaseUrl, httpStatus, body) && httpStatus == 200) {
                    JsonUtils::ValidationResult vr;
                    if (JsonUtils::ValidateJson(body, &vr, '{')) {
                        remoteVer = JsonUtils::ExtractStringField(body, "tag_name");
                    } else {
                        Log("[JsonLinter] Rejected malformed HTTP JSON from '%s': %s\n", releaseUrl.c_str(), vr.FormatError().c_str());
                    }
                }
            }

            s_progressPct.store(100);
            std::string localVer = GetInstalledVersion();
            if (!remoteVer.empty()) {
                {
                    std::lock_guard<std::mutex> lock(s_statusMutex);
                    s_remoteVersion = remoteVer;
                }
                if (localVer != remoteVer && localVer != "Local Pack") {
                    s_updateAvailable.store(true);
                    SetStatus("New patch update available (" + remoteVer + ")! Please reapply the latest patch via HachiDroid.");
                } else if (localVer == "Local Pack") {
                    s_updateAvailable.store(true);
                    SetStatus("Latest published patch: " + remoteVer + ". Reapply via HachiDroid to update.");
                } else {
                    s_updateAvailable.store(false);
                    SetStatus("Up to date (" + localVer + ").");
                }
            } else {
                SetStatus("Installed: " + localVer + " (No newer remote version manifest found).");
            }

            s_isBusy.store(false);
        }).detach();
    }

    void UpdateTranslationsAsync(bool /*forceFull*/) {
        CheckForPatchUpdateAsync();
    }
}
