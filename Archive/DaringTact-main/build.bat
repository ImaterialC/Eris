@echo off
setlocal

echo [DaringTact] Initializing MSVC Build Environment...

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

:: Resolve Git Commit Hash for DLL Version Properties
set "GIT_HASH="
where git.exe >nul 2>nul
if %errorlevel% neq 0 (
    for /d %%d in ("%LOCALAPPDATA%\GitHubDesktop\app-*") do (
        if exist "%%d\resources\app\git\cmd\git.exe" set "PATH=%%d\resources\app\git\cmd;%PATH%"
    )
)
where git.exe >nul 2>nul
if %errorlevel% equ 0 (
    for /f %%i in ('git rev-parse HEAD 2^>nul') do set "GIT_HASH=%%i"
)
if not defined GIT_HASH (
    where python.exe >nul 2>nul
    if %errorlevel% equ 0 (
        for /f %%i in ('python -c "import os; g=r'.git'; h=os.path.join(g,'HEAD'); c=open(h).read().strip() if os.path.exists(h) else ''; r=os.path.join(g, c.split(':',1)[1].strip().replace('/',os.sep)) if c.startswith('ref:') else ''; print(open(r).read().strip() if r and os.path.exists(r) else c)" 2^>nul') do set "GIT_HASH=%%i"
    )
)
if not defined GIT_HASH set "GIT_HASH=unknown"

echo [DaringTact] Git commit hash: %GIT_HASH%
echo [DaringTact] Compiling Windows version resource (version.rc)...

(
    echo #include ^<windows.h^>
    echo.
    echo VS_VERSION_INFO VERSIONINFO
    echo FILEVERSION     1,0,0,0
    echo PRODUCTVERSION  0,0,0,0
    echo FILEFLAGSMASK   VS_FFI_FILEFLAGSMASK
    echo FILEFLAGS       0
    echo FILEOS          VOS_NT_WINDOWS32
    echo FILETYPE        VFT_DLL
    echo FILESUBTYPE     VFT2_UNKNOWN
    echo BEGIN
    echo     BLOCK "StringFileInfo"
    echo     BEGIN
    echo         BLOCK "040904b0"
    echo         BEGIN
    echo             VALUE "FileDescription",  "DaringTact - Priconne Translation Framework"
    echo             VALUE "FileVersion",      "%GIT_HASH%"
    echo             VALUE "InternalName",     "dxgi.dll"
    echo             VALUE "LegalCopyright",   "Copyright (c) 2026 DaringTact Contributors"
    echo             VALUE "OriginalFilename", "dxgi.dll"
    echo             VALUE "ProductName",      "DaringTact"
    echo             VALUE "ProductVersion",   ""
    echo         END
    echo     END
    echo     BLOCK "VarFileInfo"
    echo     BEGIN
    echo         VALUE "Translation", 0x0409, 1200
    echo     END
    echo END
) > src\version.rc

rc.exe /nologo /fo version.res src\version.rc
if errorlevel 1 (
    echo [ERROR] Resource compilation failed.
    exit /b 1
)

echo [DaringTact] Compiling dxgi.dll with MinHook (x64)...

cl.exe /O2 /std:c++17 /EHa /MD /W3 /Isrc /Isrc\hook\minhook /Isrc\gui\imgui /Isrc\gui\imgui\backends ^
    src\main.cpp ^
    src\config.cpp ^
    src\proxy\dxgi_proxy.cpp ^
    src\il2cpp\il2cpp_api.cpp ^
    src\il2cpp\il2cpp_utils.cpp ^
    src\hook\detour.cpp ^
    src\hook\minhook\buffer.c ^
    src\hook\minhook\hook.c ^
    src\hook\minhook\trampoline.c ^
    src\hook\minhook\hde\hde64.c ^
    src\hooks\db_hook.cpp ^
    src\hooks\ui_hook.cpp ^
    src\hooks\story_hook.cpp ^
    src\hooks\graphics_hook.cpp ^
    src\hooks\texture_hook.cpp ^
    src\hooks\bundle_hook.cpp ^
    src\translation\translation_mgr.cpp ^
    src\translation\texture_mgr.cpp ^
    src\translation\font_mgr.cpp ^
    src\translation\text_setting_mgr.cpp ^
    src\translation\bundle_mgr.cpp ^
    src\updater\ota_updater.cpp ^
    src\plugin\plugin_mgr.cpp ^
    src\gui\gui.cpp ^
    src\gui\imgui\imgui.cpp ^
    src\gui\imgui\imgui_draw.cpp ^
    src\gui\imgui\imgui_tables.cpp ^
    src\gui\imgui\imgui_widgets.cpp ^
    src\gui\imgui\backends\imgui_impl_win32.cpp ^
    src\gui\imgui\backends\imgui_impl_dx11.cpp ^
    version.res ^
    /link /DLL /DEF:src\proxy\dxgi.def /OUT:dist\dxgi.dll ^
    user32.lib gdi32.lib comctl32.lib d3d11.lib dxgi.lib winhttp.lib

if errorlevel 1 (
    echo [ERROR] Compilation failed.
    exit /b 1
)

echo [DaringTact] Cleaning up intermediate build artifacts...
del /q *.obj *.exp *.lib version.res 2>nul
del /q dist\dxgi.exp dist\dxgi.lib dist\version.* 2>nul

echo.
echo ========================================================
echo  BUILD SUCCESSFUL!
echo  Mod output files are located in: %~dp0dist
echo  Copy 'dxgi.dll' and 'DaringTact\'
echo  directly into your Princess Connect Re:Dive JP game folder.
echo ========================================================
