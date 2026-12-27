@echo off
setlocal enabledelayedexpansion

echo ========================================================
echo  DaringTact Example Plugin - Android Build
echo ========================================================

:: 1. Search for Android NDK
set "NDK_PATH="
if defined ANDROID_NDK_ROOT set "NDK_PATH=%ANDROID_NDK_ROOT%"
if not defined NDK_PATH if defined ANDROID_NDK_HOME set "NDK_PATH=%ANDROID_NDK_HOME%"
if not defined NDK_PATH if defined NDK_ROOT set "NDK_PATH=%NDK_ROOT%"

if not defined NDK_PATH (
    if defined ANDROID_HOME (
        if exist "%ANDROID_HOME%\ndk" (
            for /d %%d in ("%ANDROID_HOME%\ndk\*") do (
                if exist "%%d\ndk-build.cmd" set "NDK_PATH=%%d"
            )
        )
    )
    if not defined NDK_PATH if exist "%LOCALAPPDATA%\Android\Sdk\ndk" (
        for /d %%d in ("%LOCALAPPDATA%\Android\Sdk\ndk\*") do (
            if exist "%%d\ndk-build.cmd" set "NDK_PATH=%%d"
        )
    )
    if not defined NDK_PATH if exist "C:\Android\ndk" (
        for /d %%d in ("C:\Android\ndk\*") do (
            if exist "%%d\ndk-build.cmd" set "NDK_PATH=%%d"
        )
    )
    if not defined NDK_PATH if exist "D:\Android\ndk" (
        for /d %%d in ("D:\Android\ndk\*") do (
            if exist "%%d\ndk-build.cmd" set "NDK_PATH=%%d"
        )
    )
)

if not defined NDK_PATH (
    echo [ERROR] Android NDK was not found.
    echo Please set ANDROID_NDK_ROOT or install NDK via Android Studio.
    exit /b 1
)

echo [Example Plugin] Found Android NDK at: %NDK_PATH%

set "CLANG_BIN="
if exist "%NDK_PATH%\toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android24-clang++.cmd" (
    set "CLANG_BIN=%NDK_PATH%\toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android24-clang++.cmd"
) else if exist "%NDK_PATH%\toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android24-clang++.exe" (
    set "CLANG_BIN=%NDK_PATH%\toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android24-clang++.exe"
)

if not defined CLANG_BIN (
    echo [ERROR] Could not find aarch64 clang++ in NDK toolchain.
    exit /b 1
)

cd /d "%~dp0"
if not exist dist mkdir dist

echo [Example Plugin] Compiling libexample_plugin.so (arm64-v8a)...

call "%CLANG_BIN%" -O2 -std=c++17 -fPIC -shared ^
    -fvisibility=hidden ^
    -I"..\..\include" ^
    example_plugin.cpp ^
    -o dist\libexample_plugin.so

if errorlevel 1 (
    echo [ERROR] Compilation failed.
    exit /b 1
)

echo.
echo ========================================================
echo  BUILD SUCCESSFUL!
echo  Output: %~dp0dist\libexample_plugin.so
echo ========================================================
