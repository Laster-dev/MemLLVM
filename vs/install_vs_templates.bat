@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_vs_templates.ps1" %*
if %ERRORLEVEL% neq 0 (
    echo [-] VS template installation failed!
    pause
    exit /b 1
)
echo [+] Visual Studio templates installed. Restart VS if currently open.
pause
