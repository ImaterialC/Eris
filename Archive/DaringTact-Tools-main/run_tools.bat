@echo off
setlocal
cd /d "%~dp0"
title DaringTact-Tools: Priconne Asset ^& Story Dumper

:: Check Python
where python >nul 2>nul
if %errorlevel% neq 0 (
    echo [ERROR] Python was not found in your PATH!
    echo Please install Python 3.10+ and add it to your PATH.
    pause
    exit /b 1
)

python main.py %*
if %errorlevel% neq 0 (
    echo.
    echo [DaringTact-Tools] Execution ended with code %errorlevel%.
    pause
)
