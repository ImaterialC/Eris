#include "version_proxy.h"
#include <stdio.h>

static HMODULE g_realVersionDll = nullptr;

#define DEFINE_PROC(name) static FARPROC o_##name = nullptr;
DEFINE_PROC(GetFileVersionInfoA)
DEFINE_PROC(GetFileVersionInfoByHandle)
DEFINE_PROC(GetFileVersionInfoExA)
DEFINE_PROC(GetFileVersionInfoExW)
DEFINE_PROC(GetFileVersionInfoSizeA)
DEFINE_PROC(GetFileVersionInfoSizeExA)
DEFINE_PROC(GetFileVersionInfoSizeExW)
DEFINE_PROC(GetFileVersionInfoSizeW)
DEFINE_PROC(GetFileVersionInfoW)
DEFINE_PROC(VerFindFileA)
DEFINE_PROC(VerFindFileW)
DEFINE_PROC(VerInstallFileA)
DEFINE_PROC(VerInstallFileW)
DEFINE_PROC(VerLanguageNameA)
DEFINE_PROC(VerLanguageNameW)
DEFINE_PROC(VerQueryValueA)
DEFINE_PROC(VerQueryValueW)

#define BIND_PROC(name) o_##name = GetProcAddress(g_realVersionDll, #name)

namespace Proxy {
    bool Init() {
        if (g_realVersionDll) return true;

        wchar_t sysDir[MAX_PATH];
        GetSystemDirectoryW(sysDir, MAX_PATH);
        wchar_t realDllPath[MAX_PATH];
        swprintf_s(realDllPath, L"%s\\version.dll", sysDir);

        g_realVersionDll = LoadLibraryW(realDllPath);
        if (!g_realVersionDll) {
            return false;
        }

        BIND_PROC(GetFileVersionInfoA);
        BIND_PROC(GetFileVersionInfoByHandle);
        BIND_PROC(GetFileVersionInfoExA);
        BIND_PROC(GetFileVersionInfoExW);
        BIND_PROC(GetFileVersionInfoSizeA);
        BIND_PROC(GetFileVersionInfoSizeExA);
        BIND_PROC(GetFileVersionInfoSizeExW);
        BIND_PROC(GetFileVersionInfoSizeW);
        BIND_PROC(GetFileVersionInfoW);
        BIND_PROC(VerFindFileA);
        BIND_PROC(VerFindFileW);
        BIND_PROC(VerInstallFileA);
        BIND_PROC(VerInstallFileW);
        BIND_PROC(VerLanguageNameA);
        BIND_PROC(VerLanguageNameW);
        BIND_PROC(VerQueryValueA);
        BIND_PROC(VerQueryValueW);

        return true;
    }

    void Shutdown() {
        if (g_realVersionDll) {
            FreeLibrary(g_realVersionDll);
            g_realVersionDll = nullptr;
        }
    }
}

// Export forwarders
extern "C" {
    BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR lptstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
        if (!o_GetFileVersionInfoA) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(LPCSTR, DWORD, DWORD, LPVOID);
        return ((Fn)o_GetFileVersionInfoA)(lptstrFilename, dwHandle, dwLen, lpData);
    }

    int WINAPI Proxy_GetFileVersionInfoByHandle(int hMem, LPCWSTR lpFileName, int v2, int v3) {
        if (!o_GetFileVersionInfoByHandle) Proxy::Init();
        typedef int (WINAPI *Fn)(int, LPCWSTR, int, int);
        return ((Fn)o_GetFileVersionInfoByHandle)(hMem, lpFileName, v2, v3);
    }

    BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD dwFlags, LPCSTR lpwstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
        if (!o_GetFileVersionInfoExA) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
        return ((Fn)o_GetFileVersionInfoExA)(dwFlags, lpwstrFilename, dwHandle, dwLen, lpData);
    }

    BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD dwFlags, LPCWSTR lpwstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
        if (!o_GetFileVersionInfoExW) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
        return ((Fn)o_GetFileVersionInfoExW)(dwFlags, lpwstrFilename, dwHandle, dwLen, lpData);
    }

    DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR lptstrFilename, LPDWORD lpdwHandle) {
        if (!o_GetFileVersionInfoSizeA) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(LPCSTR, LPDWORD);
        return ((Fn)o_GetFileVersionInfoSizeA)(lptstrFilename, lpdwHandle);
    }

    DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD dwFlags, LPCSTR lpwstrFilename, LPDWORD lpdwHandle) {
        if (!o_GetFileVersionInfoSizeExA) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCSTR, LPDWORD);
        return ((Fn)o_GetFileVersionInfoSizeExA)(dwFlags, lpwstrFilename, lpdwHandle);
    }

    DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD dwFlags, LPCWSTR lpwstrFilename, LPDWORD lpdwHandle) {
        if (!o_GetFileVersionInfoSizeExW) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCWSTR, LPDWORD);
        return ((Fn)o_GetFileVersionInfoSizeExW)(dwFlags, lpwstrFilename, lpdwHandle);
    }

    DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR lptstrFilename, LPDWORD lpdwHandle) {
        if (!o_GetFileVersionInfoSizeW) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(LPCWSTR, LPDWORD);
        return ((Fn)o_GetFileVersionInfoSizeW)(lptstrFilename, lpdwHandle);
    }

    BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR lptstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
        if (!o_GetFileVersionInfoW) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(LPCWSTR, DWORD, DWORD, LPVOID);
        return ((Fn)o_GetFileVersionInfoW)(lptstrFilename, dwHandle, dwLen, lpData);
    }

    DWORD WINAPI Proxy_VerFindFileA(DWORD uFlags, LPCSTR szFileName, LPCSTR szWinDir, LPCSTR szAppDir, LPSTR szCurDir, PUINT lpuCurDirLen, LPSTR szDestDir, PUINT lpuDestDirLen) {
        if (!o_VerFindFileA) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);
        return ((Fn)o_VerFindFileA)(uFlags, szFileName, szWinDir, szAppDir, szCurDir, lpuCurDirLen, szDestDir, lpuDestDirLen);
    }

    DWORD WINAPI Proxy_VerFindFileW(DWORD uFlags, LPCWSTR szFileName, LPCWSTR szWinDir, LPCWSTR szAppDir, LPWSTR szCurDir, PUINT lpuCurDirLen, LPWSTR szDestDir, PUINT lpuDestDirLen) {
        if (!o_VerFindFileW) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
        return ((Fn)o_VerFindFileW)(uFlags, szFileName, szWinDir, szAppDir, szCurDir, lpuCurDirLen, szDestDir, lpuDestDirLen);
    }

    DWORD WINAPI Proxy_VerInstallFileA(DWORD uFlags, LPCSTR szSrcFileName, LPCSTR szDestFileName, LPCSTR szSrcDir, LPCSTR szDestDir, LPCSTR szCurDir, LPSTR szTmpFile, PUINT lpuTmpFileLen) {
        if (!o_VerInstallFileA) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT);
        return ((Fn)o_VerInstallFileA)(uFlags, szSrcFileName, szDestFileName, szSrcDir, szDestDir, szCurDir, szTmpFile, lpuTmpFileLen);
    }

    DWORD WINAPI Proxy_VerInstallFileW(DWORD uFlags, LPCWSTR szSrcFileName, LPCWSTR szDestFileName, LPCWSTR szSrcDir, LPCWSTR szDestDir, LPCWSTR szCurDir, LPWSTR szTmpFile, PUINT lpuTmpFileLen) {
        if (!o_VerInstallFileW) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT);
        return ((Fn)o_VerInstallFileW)(uFlags, szSrcFileName, szDestFileName, szSrcDir, szDestDir, szCurDir, szTmpFile, lpuTmpFileLen);
    }

    DWORD WINAPI Proxy_VerLanguageNameA(DWORD wLang, LPSTR szLang, DWORD nSize) {
        if (!o_VerLanguageNameA) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPSTR, DWORD);
        return ((Fn)o_VerLanguageNameA)(wLang, szLang, nSize);
    }

    DWORD WINAPI Proxy_VerLanguageNameW(DWORD wLang, LPWSTR szLang, DWORD nSize) {
        if (!o_VerLanguageNameW) Proxy::Init();
        typedef DWORD (WINAPI *Fn)(DWORD, LPWSTR, DWORD);
        return ((Fn)o_VerLanguageNameW)(wLang, szLang, nSize);
    }

    BOOL WINAPI Proxy_VerQueryValueA(LPCVOID pBlock, LPCSTR lpSubBlock, LPVOID *lplpBuffer, PUINT puLen) {
        if (!o_VerQueryValueA) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(LPCVOID, LPCSTR, LPVOID*, PUINT);
        return ((Fn)o_VerQueryValueA)(pBlock, lpSubBlock, lplpBuffer, puLen);
    }

    BOOL WINAPI Proxy_VerQueryValueW(LPCVOID pBlock, LPCWSTR lpSubBlock, LPVOID *lplpBuffer, PUINT puLen) {
        if (!o_VerQueryValueW) Proxy::Init();
        typedef BOOL (WINAPI *Fn)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
        return ((Fn)o_VerQueryValueW)(pBlock, lpSubBlock, lplpBuffer, puLen);
    }
}
