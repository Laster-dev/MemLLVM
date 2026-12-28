@echo off
setlocal DisableDelayedExpansion
rem Parse the return before the updater can replace this batch file.
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0update.ps1" %* && exit /b 0 || exit /b 1
