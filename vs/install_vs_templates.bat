@echo off
setlocal DisableDelayedExpansion
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0install_vs_templates.ps1" %*
exit /b %ERRORLEVEL%
