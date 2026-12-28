@echo off
setlocal DisableDelayedExpansion
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0setup_env.ps1" -Uninstall %*
exit /b %ERRORLEVEL%
