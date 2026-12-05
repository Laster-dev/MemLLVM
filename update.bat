@echo off
setlocal
chcp 65001 >nul 2>&1
title MemLLVM SDK - Auto Updater

set "SDK_DIR=%~dp0"
cd /d "%SDK_DIR%"
setlocal EnableDelayedExpansion

(
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "!SDK_DIR!update.ps1" %*
    set "ERR=!ERRORLEVEL!"
    if not "!ERR!"=="0" (
        echo.
        echo [-] Update failed with error code: !ERR!
        pause
    )
    exit /b !ERR!
)
