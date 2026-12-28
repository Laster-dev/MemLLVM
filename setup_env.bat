@echo off
setlocal DisableDelayedExpansion
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0setup_env.ps1" %*
exit /b %ERRORLEVEL%
