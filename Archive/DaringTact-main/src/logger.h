#pragma once
#include "platform.h"
#include <stdio.h>
#include <stdarg.h>
#include <string>
#include <time.h>

#include "config.h"

#ifdef _WIN32

inline void Log(const char* fmt, ...) {
    static char logPath[MAX_PATH] = { 0 };
    if (logPath[0] == 0) {
        char dirPath[MAX_PATH] = { 0 };
        GetModuleFileNameA(nullptr, dirPath, MAX_PATH);
        char* lastSlash = strrchr(dirPath, '\\');
        if (lastSlash) *(lastSlash + 1) = 0;
        strcat_s(dirPath, "DaringTact");
        CreateDirectoryA(dirPath, nullptr);
        snprintf(logPath, sizeof(logPath), "%s\\daring_tact.log", dirPath);
    }

    char buffer[2048];
    va_list va;
    va_start(va, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, va);
    va_end(va);

    size_t len = strlen(buffer);
    if (len > 0 && buffer[len - 1] != '\n') {
        if (len + 1 < sizeof(buffer)) {
            buffer[len] = '\n';
            buffer[len + 1] = '\0';
        }
    }

    FILE* f = nullptr;
    fopen_s(&f, logPath, "a");
    if (!f) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d.%03d] %s",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            buffer);
    fclose(f);
}
#else
// Android logcat and file logging
inline void Log(const char* fmt, ...) {
    char buffer[2048];
    va_list va;
    va_start(va, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, va);
    va_end(va);

    __android_log_print(ANDROID_LOG_INFO, "DaringTact", "%s", buffer);

    std::string modDir = Config::GetModDirectory();
    if (!modDir.empty()) {
        std::string logPath = modDir + "/daringtact.log";
        FILE* f = fopen(logPath.c_str(), "a");
        if (!f) {
            static bool s_warned = false;
            if (!s_warned) {
                s_warned = true;
                __android_log_print(ANDROID_LOG_WARN, "DaringTact",
                    "[Logger] Failed to open '%s' (errno %d: %s). Falling back to internal files dir.",
                    logPath.c_str(), errno, strerror(errno));
            }
            logPath = "/data/data/jp.co.cygames.princessconnectredive/files/daringtact.log";
            f = fopen(logPath.c_str(), "a");
        }
        if (f) {
            time_t rawtime;
            time(&rawtime);
            struct tm ti;
            localtime_r(&rawtime, &ti);
            fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] %s",
                    ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                    ti.tm_hour, ti.tm_min, ti.tm_sec,
                    buffer);
            size_t len = strlen(buffer);
            if (len == 0 || buffer[len - 1] != '\n') {
                fputc('\n', f);
            }
            fclose(f);
        }
    }
}
#endif

namespace Logger {
    inline void Log(const char* msg) {
        ::Log("%s", msg);
    }

    inline void InitSession(const std::string& modDir) {
#ifdef _WIN32
        // Clear previous session log file
        std::string logPath = modDir + "\\daring_tact.log";
        DeleteFileA(logPath.c_str());

        std::string dumpsDir = Config::GetDumpsDirectory();
        DWORD dumpsAttr = GetFileAttributesA(dumpsDir.c_str());
        if (dumpsAttr != INVALID_FILE_ATTRIBUTES && (dumpsAttr & FILE_ATTRIBUTE_DIRECTORY)) {
            // Clear previous session legacy dump files in Dumps/
            DeleteFileA((dumpsDir + "\\dumped_ui.json").c_str());
            DeleteFileA((dumpsDir + "\\dumped_ui.txt").c_str());
            DeleteFileA((dumpsDir + "\\dumped_db.txt").c_str());
            DeleteFileA((dumpsDir + "\\dumped_story.txt").c_str());

            // Clear dumped_stories directory in dumpsDir
            std::string dumpedStoriesPath = dumpsDir + "\\dumped_stories";
            WIN32_FIND_DATAA fd;
            HANDLE hFind = FindFirstFileA((dumpedStoriesPath + "\\*").c_str(), &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0) {
                        DeleteFileA((dumpedStoriesPath + "\\" + fd.cFileName).c_str());
                    }
                } while (FindNextFileA(hFind, &fd));
                FindClose(hFind);
            }
        }

        // Also clean legacy translations dump files if present
        DeleteFileA((modDir + "\\translations\\dumped_ui.json").c_str());
        DeleteFileA((modDir + "\\translations\\dumped_ui.txt").c_str());
        DeleteFileA((modDir + "\\translations\\dumped_db.txt").c_str());
        DeleteFileA((modDir + "\\translations\\dumped_story.txt").c_str());

        ::Log("=== Princess Connect Re:Dive JP - DaringTact Mod Started ===");
#else
        std::string logPath = modDir + "/daringtact.log";
        remove(logPath.c_str());
        remove("/data/data/jp.co.cygames.princessconnectredive/files/daringtact.log");
        ::Log("=== Princess Connect Re:Dive JP - DaringTact Mod Started ===");
#endif
    }
}
