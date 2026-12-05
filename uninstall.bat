@echo off
setlocal
chcp 65001 >nul 2>&1
title MemLLVM SDK - Uninstaller

cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup_env.ps1" -Uninstall %*
if %ERRORLEVEL% neq 0 (
    echo.
    echo [-] Uninstall failed with error code: %ERRORLEVEL%
    pause
    exit /b %ERRORLEVEL%
)
