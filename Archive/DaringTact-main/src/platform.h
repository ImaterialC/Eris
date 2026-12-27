#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>
typedef HMODULE ModuleHandle_t;
#else
#include <stdint.h>
#include <stddef.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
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
#ifdef __cplusplus
#ifndef __try
#define __try try
#endif
#ifndef __except
#define __except(x) catch (...)
#endif
#else
#undef __try
#define __try if (1)
#undef __except
#define __except(x) else if (0)
#endif
#ifndef EXCEPTION_EXECUTE_HANDLER
#define EXCEPTION_EXECUTE_HANDLER 1
#endif

// Safe memory reading/writing helpers for cross-platform crash prevention (C++ only)
#ifdef __cplusplus
struct ThreadProbePipe {
    int pfd[2];
    bool dirty = false;
    struct PageSlot {
        uintptr_t page = 0;
        uint32_t hitsLeft = 0;
    };
    PageSlot pageCache[64] = {};

    ThreadProbePipe() {
#if defined(O_CLOEXEC) && defined(O_NONBLOCK)
        if (pipe2(pfd, O_CLOEXEC | O_NONBLOCK) != 0) {
            pfd[0] = -1;
            pfd[1] = -1;
        }
#else
        if (pipe(pfd) != 0) {
            pfd[0] = -1;
            pfd[1] = -1;
        } else {
            fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL, 0) | O_NONBLOCK);
            fcntl(pfd[1], F_SETFL, fcntl(pfd[1], F_GETFL, 0) | O_NONBLOCK);
            fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
            fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
        }
#endif
    }
    ~ThreadProbePipe() {
        if (pfd[0] >= 0) close(pfd[0]);
        if (pfd[1] >= 0) close(pfd[1]);
    }
};

template<typename T>
inline bool SafeReadMemory(const void* address, T* outVal) {
    if (!address || !outVal || (uintptr_t)address < 0x10000 || (uintptr_t)address > 0x00007FFFFFFFFFFFULL) {
        return false;
    }
    if (sizeof(T) > 4096) {
        return false;
    }
    // Using a thread-local non-blocking pipe avoids Android Zygote seccomp restrictions
    // (which block process_vm_readv with SIGSYS in standard app sandboxes).
    thread_local ThreadProbePipe probe;
    if (probe.pfd[0] < 0 || probe.pfd[1] < 0) {
        return false;
    }

    const uintptr_t startPage = (uintptr_t)address >> 12;
    const uintptr_t endPage = ((uintptr_t)address + sizeof(T) - 1) >> 12;
    if (startPage == endPage && startPage != 0) {
        ThreadProbePipe::PageSlot& slot = probe.pageCache[startPage & 63];
        if (slot.page == startPage && slot.hitsLeft > 0) {
            --slot.hitsLeft;
            memcpy(outVal, address, sizeof(T));
            return true;
        }
    }

    if (probe.dirty) {
        char stale[64];
        while (read(probe.pfd[0], stale, sizeof(stale)) > 0) {}
        probe.dirty = false;
    }

    ssize_t written = write(probe.pfd[1], address, sizeof(T));
    if (written == (ssize_t)sizeof(T)) {
        ssize_t rd = read(probe.pfd[0], outVal, sizeof(T));
        if (rd == (ssize_t)sizeof(T)) {
            if (startPage == endPage && startPage != 0) {
                ThreadProbePipe::PageSlot& slot = probe.pageCache[startPage & 63];
                slot.page = startPage;
                slot.hitsLeft = 128;
            }
            return true;
        }
        if (rd > 0) {
            written -= rd;
        }
    }
    if (written > 0) {
        probe.dirty = true;
        while (written > 0) {
            char drain[64];
            size_t chunk = (size_t)written > sizeof(drain) ? sizeof(drain) : (size_t)written;
            ssize_t rd = read(probe.pfd[0], drain, chunk);
            if (rd <= 0) break;
            written -= rd;
        }
        if (written <= 0) {
            probe.dirty = false;
        }
    }
    return false;
}

template<typename T>
inline bool SafeWriteMemory(void* address, const T& val) {
    if (!address || (uintptr_t)address < 0x10000) {
        return false;
    }
    T existing;
    if (!SafeReadMemory<T>(address, &existing)) {
        return false;
    }
    *(T*)address = val;
    return true;
}

inline bool SafeReadPtr(const void* address, void** outVal) {
    return SafeReadMemory<void*>(address, outVal);
}

inline bool SafeReadInt32(const void* address, int32_t* outVal) {
    return SafeReadMemory<int32_t>(address, outVal);
}

inline bool SafeReadBool(const void* address, bool* outVal) {
    return SafeReadMemory<bool>(address, outVal);
}

inline bool SafeWritePtr(void* address, void* val) {
    return SafeWriteMemory<void*>(address, val);
}

inline bool SafeWriteInt32(void* address, int32_t val) {
    return SafeWriteMemory<int32_t>(address, val);
}

inline bool SafeWriteBool(void* address, bool val) {
    return SafeWriteMemory<bool>(address, val);
}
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

inline BOOL DeleteFileA(const char* lpFileName) {
    if (!lpFileName) return FALSE;
    return (unlink(lpFileName) == 0 || errno == ENOENT) ? TRUE : FALSE;
}

inline bool MatchPosixFindPattern(const std::string& pattern, const char* name) {
    if (!name) return false;
    if (pattern == "*" || pattern == "*.*") return true;
    return fnmatch(pattern.c_str(), name, 0) == 0;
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

        if (MatchPosixFindPattern(pattern, entry->d_name)) {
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

        if (MatchPosixFindPattern(st->pattern, entry->d_name)) {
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

#if defined(_WIN32) && defined(__cplusplus)
__declspec(noinline) inline bool SafeReadBytesSEH(const void* address, void* outVal, size_t size) {
    if (!address || !outVal || (uintptr_t)address < 0x10000) {
        return false;
    }
    __try {
        const volatile uint8_t* src = reinterpret_cast<const volatile uint8_t*>(address);
        uint8_t* dst = reinterpret_cast<uint8_t*>(outVal);
        if (size == 8) {
            uint64_t v = *reinterpret_cast<const volatile uint64_t*>(src);
            memcpy(dst, &v, 8);
        } else if (size == 4) {
            uint32_t v = *reinterpret_cast<const volatile uint32_t*>(src);
            memcpy(dst, &v, 4);
        } else if (size == 1) {
            *dst = *src;
        } else {
            for (size_t i = 0; i < size; ++i) {
                dst[i] = src[i];
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool SafeWriteBytesSEH(void* address, const void* inVal, size_t size) {
    if (!address || !inVal || (uintptr_t)address < 0x10000) {
        return false;
    }
    __try {
        volatile uint8_t* dst = reinterpret_cast<volatile uint8_t*>(address);
        const uint8_t* src = reinterpret_cast<const uint8_t*>(inVal);
        if (size == 8) {
            uint64_t v;
            memcpy(&v, src, 8);
            *reinterpret_cast<volatile uint64_t*>(dst) = v;
        } else if (size == 4) {
            uint32_t v;
            memcpy(&v, src, 4);
            *reinterpret_cast<volatile uint32_t*>(dst) = v;
        } else if (size == 1) {
            *dst = *src;
        } else {
            for (size_t i = 0; i < size; ++i) {
                dst[i] = src[i];
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template<typename T>
inline bool SafeReadMemory(const void* address, T* outVal) {
    return SafeReadBytesSEH(address, outVal, sizeof(T));
}

template<typename T>
inline bool SafeWriteMemory(void* address, const T& val) {
    return SafeWriteBytesSEH(address, &val, sizeof(T));
}

inline bool SafeReadPtr(const void* address, void** outVal) {
    return SafeReadMemory<void*>(address, outVal);
}

inline bool SafeReadInt32(const void* address, int32_t* outVal) {
    return SafeReadMemory<int32_t>(address, outVal);
}

inline bool SafeReadBool(const void* address, bool* outVal) {
    return SafeReadMemory<bool>(address, outVal);
}

inline bool SafeWritePtr(void* address, void* val) {
    return SafeWriteMemory<void*>(address, val);
}

inline bool SafeWriteInt32(void* address, int32_t val) {
    return SafeWriteMemory<int32_t>(address, val);
}

inline bool SafeWriteBool(void* address, bool val) {
    return SafeWriteMemory<bool>(address, val);
}
#endif
