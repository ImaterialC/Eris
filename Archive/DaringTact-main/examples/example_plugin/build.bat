@echo off
setlocal

echo ========================================================
echo  DaringTact Example Plugin - Windows Build
echo ========================================================

:: 1. If already in a developer command prompt, proceed
if defined VSCMD_VER goto :CHECK_CL
where cl.exe >nul 2>nul
if %errorlevel% equ 0 goto :CHECK_CL

:: 2. Check standard Visual Studio / BuildTools install locations
set "VCVARS="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
)
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"

if not defined VCVARS goto :NO_VCVARS
call "%VCVARS%"
:NO_VCVARS

:CHECK_CL
where cl.exe >nul 2>nul
if errorlevel 1 goto :NO_CL
goto :CL_FOUND

:NO_CL
echo [ERROR] Failed to locate MSVC x64 compiler (cl.exe).
echo Please run this script from a Visual Studio Developer Command Prompt
echo or ensure Visual Studio / Build Tools (C++ x64) is installed.
exit /b 1

:CL_FOUND
cd /d "%~dp0"
if not exist dist mkdir dist

echo [Example Plugin] Compiling example_plugin.dll (x64)...

cl.exe /O2 /std:c++17 /EHsc /MD /W3 /I"..\..\include" /DDARINGTACT_PLUGIN_EXPORT ^
    example_plugin.cpp ^
    /link /DLL /OUT:dist\example_plugin.dll

if errorlevel 1 (
    echo [ERROR] Compilation failed.
    exit /b 1
)

del /q *.obj dist\example_plugin.exp dist\example_plugin.lib 2>nul

echo.
echo ========================================================
echo  BUILD SUCCESSFUL!
echo  Output: %~dp0dist\example_plugin.dll
echo  Copy 'example_plugin.dll' into:
echo    ^<GameDirectory^>\DaringTact\plugins\
echo ========================================================
