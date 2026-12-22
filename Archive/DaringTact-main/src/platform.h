#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef HMODULE ModuleHandle_t;
#else
#include <stdint.h>
#include <stddef.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <string.h>
#include <string>
#include <android/log.h>

typedef void* ModuleHandle_t;
typedef void* HINSTANCE;
typedef void* HANDLE;
typedef uint32_t DWORD;
typedef int32_t BOOL;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef MAX_PATH
#define MAX_PATH 512
#endif

// Windows MSVC Structured Exception Handling (SEH) shims for Linux/Android GCC/Clang
#ifndef __try
#define __try if (true)
#endif
#ifndef __except
#define __except(x) else if (false)
#endif
#ifndef EXCEPTION_EXECUTE_HANDLER
#define EXCEPTION_EXECUTE_HANDLER 1
#endif

// File & Thread shims
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010
#define FILE_ATTRIBUTE_NORMAL    0x00000080

struct WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    char cFileName[MAX_PATH];
};

struct AndroidFindState {
    DIR* dir;
    std::string dirPath;
    std::string pattern;
};

inline void Sleep(DWORD ms) {
    usleep(ms * 1000);
}

inline DWORD GetFileAttributesA(const char* lpFileName) {
    struct stat st;
    if (stat(lpFileName, &st) != 0) {
        return INVALID_FILE_ATTRIBUTES;
    }
    if (S_ISDIR(st.st_mode)) {
        return FILE_ATTRIBUTE_DIRECTORY;
    }
    return FILE_ATTRIBUTE_NORMAL;
}

inline BOOL CreateDirectoryA(const char* lpPathName, void* lpSecurityAttributes) {
    return (mkdir(lpPathName, 0755) == 0 || errno == EEXIST) ? TRUE : FALSE;
}

inline HANDLE FindFirstFileA(const char* lpFileName, WIN32_FIND_DATAA* lpFindFileData) {
    std::string s(lpFileName);
    size_t lastSlash = s.find_last_of("/\\");
    std::string dirPath = (lastSlash != std::string::npos) ? s.substr(0, lastSlash) : ".";
    std::string pattern = (lastSlash != std::string::npos) ? s.substr(lastSlash + 1) : s;

    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return INVALID_HANDLE_VALUE;

    AndroidFindState* st = new AndroidFindState();
    st->dir = dir;
    st->dirPath = dirPath;
    st->pattern = pattern;

    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        // Simple wildcard check (*.json, *.png, *, etc.)
        bool match = false;
        if (pattern == "*" || pattern == "*.*") {
            match = true;
        } else if (pattern.size() > 1 && pattern[0] == '*') {
            std::string ext = pattern.substr(1);
            size_t nlen = strlen(entry->d_name);
            if (nlen >= ext.size() && strcmp(entry->d_name + nlen - ext.size(), ext.c_str()) == 0) {
                match = true;
            }
        } else if (pattern == entry->d_name) {
            match = true;
        }

        if (match) {
            strncpy(lpFindFileData->cFileName, entry->d_name, MAX_PATH - 1);
            lpFindFileData->cFileName[MAX_PATH - 1] = 0;
            std::string full = dirPath + "/" + entry->d_name;
            lpFindFileData->dwFileAttributes = GetFileAttributesA(full.c_str());
            return (HANDLE)st;
        }
    }

    closedir(dir);
    delete st;
    return INVALID_HANDLE_VALUE;
}

inline BOOL FindNextFileA(HANDLE hFindFile, WIN32_FIND_DATAA* lpFindFileData) {
    if (hFindFile == INVALID_HANDLE_VALUE || !hFindFile) return FALSE;
    AndroidFindState* st = (AndroidFindState*)hFindFile;

    struct dirent* entry;
    while ((entry = readdir(st->dir)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        bool match = false;
        if (st->pattern == "*" || st->pattern == "*.*") {
            match = true;
        } else if (st->pattern.size() > 1 && st->pattern[0] == '*') {
            std::string ext = st->pattern.substr(1);
            size_t nlen = strlen(entry->d_name);
            if (nlen >= ext.size() && strcmp(entry->d_name + nlen - ext.size(), ext.c_str()) == 0) {
                match = true;
            }
        } else if (st->pattern == entry->d_name) {
            match = true;
        }

        if (match) {
            strncpy(lpFindFileData->cFileName, entry->d_name, MAX_PATH - 1);
            lpFindFileData->cFileName[MAX_PATH - 1] = 0;
            std::string full = st->dirPath + "/" + entry->d_name;
            lpFindFileData->dwFileAttributes = GetFileAttributesA(full.c_str());
            return TRUE;
        }
    }
    return FALSE;
}

inline BOOL FindClose(HANDLE hFindFile) {
    if (hFindFile == INVALID_HANDLE_VALUE || !hFindFile) return FALSE;
    AndroidFindState* st = (AndroidFindState*)hFindFile;
    if (st->dir) closedir(st->dir);
    delete st;
    return TRUE;
}

#endif
