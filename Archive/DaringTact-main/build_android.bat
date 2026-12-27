@echo off
setlocal enabledelayedexpansion

echo ========================================================
echo  DaringTact Android Build Script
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
    where ndk-build.cmd >nul 2>nul
    if %errorlevel% equ 0 (
        for /f "tokens=*" %%i in ('where ndk-build.cmd') do (
            set "NDK_PATH=%%~dpi"
        )
    )
)

if not defined NDK_PATH (
    echo [ERROR] Android NDK was not found.
    echo Please set ANDROID_NDK_ROOT or ensure NDK is installed via Android Studio.
    echo You can install it from: https://developer.android.com/ndk/downloads
    echo Or run via Android Studio SDK Manager.
    exit /b 1
)

echo [DaringTact] Found Android NDK at: %NDK_PATH%
echo [DaringTact] Building libdaringtact.so (arm64-v8a)...

pushd "%~dp0"
call "%NDK_PATH%\ndk-build.cmd" -B NDK_PROJECT_PATH=. APP_BUILD_SCRIPT=jni\Android.mk NDK_APPLICATION_MK=jni\Application.mk
set "BUILD_RES=%errorlevel%"
popd

if %BUILD_RES% neq 0 (
    echo [ERROR] Android NDK build failed!
    exit /b 1
)

echo.
echo ========================================================
echo  BUILD SUCCESSFUL!
echo  Compiled libraries:
echo    - %~dp0libs\arm64-v8a\libdaringtact.so (Real devices)
echo ========================================================
