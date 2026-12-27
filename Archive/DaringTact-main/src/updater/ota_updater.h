#pragma once
#include <string>
#include <atomic>

#ifdef __ANDROID__
#include <jni.h>
#endif

namespace OtaUpdater {
    void Init();
#ifdef __ANDROID__
    void SetJavaVM(JavaVM* vm);
    JavaVM* GetJavaVM();
#endif

    std::string GetInstalledVersion();
    std::string GetInstalledCommit();
    std::string GetRemoteVersion();
    bool IsUpdateAvailable();
    std::string GetStatusMessage();
    bool IsBusy();
    int GetSyncProgressPercent();

    // Asynchronous lightweight patch update check (notifies user to reapply patch via HachiDroid)
    void CheckForPatchUpdateAsync();
    void UpdateTranslationsAsync(bool forceFull = false);
}
