@echo off
setlocal

cd /d "%~dp0"
echo =======================================================================
echo          MemLLVM Automated Release Artifacts Synchronizer
echo =======================================================================

if not "%LLVM_PATH%"=="" set "LLVM_ROOT=%LLVM_PATH%"
if "%LLVM_ROOT%"=="" if not "%LLVM_DIR%"=="" set "LLVM_ROOT=%LLVM_DIR%"
if "%LLVM_ROOT%"=="" if not "%LLVM_HOME%"=="" set "LLVM_ROOT=%LLVM_HOME%"

if "%CLANG_BIN%"=="" (
    if not "%LLVM_ROOT%"=="" (
        if exist "%LLVM_ROOT%\bin\clang-cl.exe" set "CLANG_BIN=%LLVM_ROOT%\bin\clang-cl.exe"
        if exist "%LLVM_ROOT%\clang-cl.exe" set "CLANG_BIN=%LLVM_ROOT%\clang-cl.exe"
    )
)
if "%CLANG_BIN%"=="" where clang-cl.exe >nul 2>&1 && set "CLANG_BIN=clang-cl.exe"

if "%CLANG_BIN%"=="" (
    echo =======================================================================
    echo [-] ERROR: LLVM environment variable is not configured!
    echo [-] You must set LLVM_PATH or LLVM_DIR pointing to your LLVM installation.
    echo [-] Example: set LLVM_PATH=C:\path\to\llvm
    echo =======================================================================
    exit /b 1
)

echo [*] Step 1: Building LTL library...
call ltl\build_ltl.bat
if %ERRORLEVEL% neq 0 ( echo [-] Failed to build LTL! & exit /b 1 )

echo [*] Step 2: Compiling all examples...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File examples\build_all.ps1
if %ERRORLEVEL% neq 0 ( echo [-] Failed to compile examples! & exit /b 1 )

echo [*] Step 3: Syncing to release_artifacts/...
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$dist='release_artifacts'; New-Item -ItemType Directory -Path $dist -Force | Out-Null; @('build\MemLLVM\Release\MemLLVM.dll','examples\box2d\box2d.bin','examples\chip8\chip8.bin','examples\doom\doom.bin','examples\doom\doom1.wad','examples\imgui\imgui_demo.bin') | ForEach-Object { Copy-Item $_ $dist -Force; $n=Split-Path $_ -Leaf; Write-Host ('  [+] Synced {0} ({1:F2} KB)' -f $n, ((Get-Item (Join-Path $dist $n)).Length / 1KB)) }"

echo =======================================================================
echo [+] All release artifacts successfully built and synchronized!
echo [*] To publish, simply commit and push with 'release' in the message:
echo     git add release_artifacts/
echo     git commit -m "release: update binaries"
echo     git push origin master
echo =======================================================================
