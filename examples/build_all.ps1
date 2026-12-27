# =======================================================================
# MemLLVM Examples Suite - Zero-Python PowerShell Batch Builder
# Builds all 7 showcase flat binaries using clang-cl, lld-link & memllvm_pack.exe
# =======================================================================

param(
    [string]$Target = ""
)

$ErrorActionPreference = 'Stop'

$ScriptDir = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($ScriptDir)) {
    $ScriptDir = (Get-Item .).FullName
}
$RepoRoot = (Resolve-Path (Join-Path $ScriptDir "..")).Path

function Resolve-LlvmTool {
    param([string]$ToolName)
    $envKey = $ToolName.ToUpper().Replace("-", "_")
    $envDirect = [Environment]::GetEnvironmentVariable($envKey)
    if ($envDirect) {
        if (Test-Path $envDirect) { return $envDirect }
        $cmd = Get-Command $envDirect -ErrorAction SilentlyContinue
        if ($cmd) { return $cmd.Source }
    }
    foreach ($var in @("LLVM_PATH", "LLVM_DIR", "LLVM_ROOT", "LLVMInstallDir")) {
        $base = [Environment]::GetEnvironmentVariable($var)
        if ($base -and (Test-Path $base)) {
            foreach ($cand in @((Join-Path $base "bin\$ToolName.exe"), (Join-Path $base "$ToolName.exe"))) {
                if (Test-Path $cand) { return $cand }
            }
        }
    }
    foreach ($cand in @(
        "C:\LLVM-22-plugin\bin\$ToolName.exe",
        "C:\LLVM-22-dev\bin\$ToolName.exe",
        "C:\Program Files\LLVM\bin\$ToolName.exe"
    )) {
        if (Test-Path $cand) { return $cand }
    }
    $cmd = Get-Command "$ToolName.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "Required LLVM tool '$ToolName' not found. Set LLVM_PATH or LLVMInstallDir."
}

function Resolve-PluginDll {
    if ($env:PLUGIN_DLL -and (Test-Path $env:PLUGIN_DLL)) { return $env:PLUGIN_DLL }
    foreach ($cand in @(
        (Join-Path $RepoRoot "bin\MemLLVM.dll"),
        (Join-Path $RepoRoot "build\MemLLVM\Release\MemLLVM.dll"),
        (Join-Path $RepoRoot "build\Release\MemLLVM.dll"),
        (Join-Path $RepoRoot "release_artifacts\MemLLVM.dll")
    )) {
        if (Test-Path $cand) { return $cand }
    }
    throw "MemLLVM.dll not found. Build MemLLVM or set PLUGIN_DLL."
}

function Resolve-RcAndSdkIncludes {
    $baseBin = "C:\Program Files (x86)\Windows Kits\10\bin"
    $baseInc = "C:\Program Files (x86)\Windows Kits\10\Include"
    $rcExe = $null
    $cmd = Get-Command "rc.exe" -ErrorAction SilentlyContinue
    if ($cmd) { $rcExe = $cmd.Source }

    $umInc = $null
    $sharedInc = $null
    if (Test-Path $baseInc) {
        $versions = Get-ChildItem $baseInc -Directory | Where-Object { $_.Name -match '^10\.' } |
            Sort-Object { [version]$_.Name } -Descending
        foreach ($v in $versions) {
            $u = Join-Path $v.FullName "um"
            $s = Join-Path $v.FullName "shared"
            if ((Test-Path $u) -and (Test-Path $s)) {
                if (-not $umInc) { $umInc = $u; $sharedInc = $s }
                if (-not $rcExe) {
                    $candRc = Join-Path $baseBin "$($v.Name)\x64\rc.exe"
                    if (Test-Path $candRc) { $rcExe = $candRc }
                }
                if ($rcExe -and $umInc) { break }
            }
        }
    }
    if (-not $rcExe) {
        foreach ($cand in @("C:\LLVM-22-plugin\bin\llvm-rc.exe", "C:\LLVM-22-dev\bin\llvm-rc.exe")) {
            if (Test-Path $cand) { $rcExe = $cand; break }
        }
    }
    if (-not $rcExe) { throw "Resource compiler (rc.exe / llvm-rc.exe) not found." }
    return @{ Rc = $rcExe; Um = $umInc; Shared = $sharedInc }
}

$ClangCl = Resolve-LlvmTool "clang-cl"
$LldLink = Resolve-LlvmTool "lld-link"
$PluginDll = Resolve-PluginDll
$PackExe = Join-Path $RepoRoot "Tools\memllvm_pack.exe"
$MemLlvmLd = Join-Path $RepoRoot "Tools\memllvm-ld.exe"
if (-not (Test-Path $MemLlvmLd)) { throw "Tools\memllvm-ld.exe not found. Build Tools first." }
if (-not (Test-Path $PackExe)) { throw "Tools\memllvm_pack.exe not found. Build Tools first." }
$LtlLib = Join-Path $RepoRoot "ltl\ltl.lib"
$LtlInc = Join-Path $RepoRoot "ltl\include"
$RelDir = Join-Path $RepoRoot "release_artifacts"

function Invoke-ParallelCompile {
    param(
        [string[]]$Sources,
        [string[]]$BaseArgs,
        [string]$ObjDir
    )
    New-Item -ItemType Directory -Path $ObjDir -Force | Out-Null
    $pool = [RunspaceFactory]::CreateRunspacePool(1, [Math]::Max(2, [Environment]::ProcessorCount))
    $pool.Open()
    $jobs = [System.Collections.Generic.List[object]]::new()

    $sb = {
        param($Compiler, $ArgsList, $Src, $Obj)
        $fullArgs = @($ArgsList) + @("-c", $Src, "/Fo:$Obj")
        $output = (& $Compiler @fullArgs 2>&1 | Out-String)
        [pscustomobject]@{
            ExitCode = $LASTEXITCODE
            Src      = $Src
            Obj      = $Obj
            Output   = $output.Trim()
        }
    }

    $objs = [System.Collections.Generic.List[string]]::new()
    foreach ($src in $Sources) {
        $obj = Join-Path $ObjDir ([System.IO.Path]::GetFileNameWithoutExtension($src) + ".obj")
        $objs.Add($obj)
        $ps = [powershell]::Create()
        $ps.RunspacePool = $pool
        [void]$ps.AddScript($sb).AddArgument($ClangCl).AddArgument($BaseArgs).AddArgument($src).AddArgument($obj)
        $jobs.Add(@{ Ps = $ps; Handle = $ps.BeginInvoke() })
    }

    $failed = $false
    foreach ($j in $jobs) {
        $res = $j.Ps.EndInvoke($j.Handle)
        $j.Ps.Dispose()
        if ($res.ExitCode -ne 0) {
            Write-Host ("[-] Compile failed: " + $res.Src) -ForegroundColor Red
            Write-Host $res.Output
            $failed = $true
        }
    }
    $pool.Close()
    $pool.Dispose()
    if ($failed) { throw "Compilation failed." }
    return ,$objs.ToArray()
}

function Invoke-FinishExample {
    param(
        [string]$ExePath,
        [string]$BinPath,
        [string[]]$CleanupPaths
    )
    if (-not (Test-Path $BinPath)) {
        throw "memllvm-ld did not produce $BinPath"
    }
    foreach ($p in $CleanupPaths) {
        if ($p -and (Test-Path $p)) { Remove-Item -Recurse -Force $p -ErrorAction SilentlyContinue }
    }
    if (Test-Path $RelDir) {
        Copy-Item $BinPath (Join-Path $RelDir (Split-Path $BinPath -Leaf)) -Force
    }
}

function Build-Box2D {
    $dir = Join-Path $ScriptDir "box2d"
    $objDir = Join-Path $dir "obj"
    $srcs = @(Get-ChildItem (Join-Path $dir "src\*.c") | Sort-Object Name | ForEach-Object { $_.FullName })
    $srcs += (Join-Path $dir "main.c")
    $flags = @("/MT", "-DWIN32", "-D_WINDOWS", "-DNDEBUG", "-DNOMINMAX", "-DB2_SIMD_SSE2",
               "-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_DEPRECATE",
               "/GS-", "/GR-", "/Gy", "/clang:-ffunction-sections", "/clang:-fdata-sections",
               "/clang:-fno-exceptions", "/clang:-fno-builtin", "/O1", "/clang:-Oz", "/W0",
               "/clang:-fpass-plugin=$PluginDll", "-I$LtlInc", "-I$(Join-Path $dir 'include')", "-I$(Join-Path $dir 'src')")
    $objs = Invoke-ParallelCompile -Sources $srcs -BaseArgs $flags -ObjDir $objDir
    $exe = Join-Path $dir "box2d_temp.exe"
    $bin = Join-Path $dir "box2d.bin"
    & $MemLlvmLd /subsystem:windows /entry:main /nodefaultlib /safeseh:no /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $LtlLib @objs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for Box2D" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @($exe, $objDir)
    return $bin
}

function Build-Chip8 {
    $dir = Join-Path $ScriptDir "chip8"
    $objDir = Join-Path $dir "obj"
    $srcs = @((Join-Path $dir "chip8_core.cpp"), (Join-Path $dir "main.cpp"))
    $flags = @("/MT", "/std:c++20", "-DNDEBUG", "-D_WINDOWS", "-D_WIN64", "-DNOMINMAX",
               "/GS-", "/GR-", "/Gy", "/clang:-ffunction-sections", "/clang:-fdata-sections",
               "/clang:-fno-exceptions", "/clang:-fno-builtin", "/O1", "/clang:-Oz",
               "/clang:-fpass-plugin=$PluginDll", "-I$LtlInc", "-I$dir")
    $objs = Invoke-ParallelCompile -Sources $srcs -BaseArgs $flags -ObjDir $objDir
    $exe = Join-Path $dir "chip8_temp.exe"
    $bin = Join-Path $dir "chip8.bin"
    & $MemLlvmLd /subsystem:windows /entry:main /nodefaultlib /safeseh:no /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $LtlLib @objs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for CHIP-8" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @($exe, $objDir)
    return $bin
}

function Build-Doom {
    $dir = Join-Path $ScriptDir "doom"
    $objDir = Join-Path $dir "obj"
    $srcDir = Join-Path $dir "src"
    $names = @(
        "am_map.c","d_event.c","d_items.c","d_iwad.c","d_loop.c","d_main.c",
        "d_mode.c","d_net.c","doomdef.c","doomgeneric.c","doomgeneric_win.c",
        "doomstat.c","dstrings.c","dummy.c","f_finale.c","f_wipe.c","g_game.c",
        "gusconf.c","hu_lib.c","hu_stuff.c","i_cdmus.c","i_endoom.c","i_input.c",
        "i_joystick.c","i_scale.c","i_sound.c","i_system.c","i_timer.c","i_video.c",
        "icon.c","info.c","m_argv.c","m_bbox.c","m_cheat.c","m_config.c",
        "m_controls.c","m_fixed.c","m_menu.c","m_misc.c","m_random.c","memio.c",
        "p_ceilng.c","p_doors.c","p_enemy.c","p_floor.c","p_inter.c","p_lights.c",
        "p_map.c","p_maputl.c","p_mobj.c","p_plats.c","p_pspr.c","p_saveg.c",
        "p_setup.c","p_sight.c","p_spec.c","p_switch.c","p_telept.c","p_tick.c",
        "p_user.c","r_bsp.c","r_data.c","r_draw.c","r_main.c","r_plane.c",
        "r_segs.c","r_sky.c","r_things.c","s_sound.c","sha1.c","sounds.c",
        "st_lib.c","st_stuff.c","statdump.c","tables.c","v_video.c","w_checksum.c",
        "w_file.c","w_file_stdc.c","w_main.c","w_wad.c","wi_stuff.c","z_zone.c"
    )
    $srcs = @($names | ForEach-Object { Join-Path $srcDir $_ })
    $flags = @("/MT", "-DWIN32", "-D_WINDOWS", "-DNDEBUG", "-DNOMINMAX",
               "-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_DEPRECATE",
               "/GS-", "/GR-", "/Gy", "/clang:-ffunction-sections", "/clang:-fdata-sections",
               "/clang:-fno-exceptions", "/clang:-fno-builtin", "/O1", "/clang:-Oz", "/W0",
               "/clang:-fpass-plugin=$PluginDll", "-I$LtlInc", "-I$srcDir")
    $objs = Invoke-ParallelCompile -Sources $srcs -BaseArgs $flags -ObjDir $objDir
    $exe = Join-Path $dir "doom_temp.exe"
    $bin = Join-Path $dir "doom.bin"
    & $MemLlvmLd /subsystem:windows /entry:main /nodefaultlib /safeseh:no /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $LtlLib @objs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for DOOM" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @($exe, $objDir)
    return $bin
}

function Build-ImGui {
    $dir = Join-Path $ScriptDir "imgui"
    Push-Location $dir
    try {
        $env:CLANG_BIN = $ClangCl
        $env:LLD_BIN = $LldLink
        $env:PLUGIN_DLL = $PluginDll
        & cmd.exe /c (Join-Path $dir "build_imgui_demo.bat") | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "build_imgui_demo.bat failed" }
        $bin = Join-Path $dir "imgui_demo.bin"
        if (Test-Path $RelDir) { Copy-Item $bin (Join-Path $RelDir "imgui_demo.bin") -Force }
        return $bin
    } finally {
        Pop-Location
    }
}

function Build-Sqlite {
    $dir = Join-Path $ScriptDir "sqlite"
    $src = Join-Path $dir "shell.c"
    $obj = Join-Path $dir "shell.obj"
    $exe = Join-Path $dir "sqlite3.exe"
    $bin = Join-Path $dir "sqlite3.bin"
    & $ClangCl /c /nologo /W3 /MT "/clang:-fpass-plugin=$PluginDll" /GS- /clang:-ffreestanding /clang:-fno-builtin /clang:-fno-jump-tables /clang:-fno-exceptions /clang:-fno-rtti /D_HAS_EXCEPTIONS=0 /Gy /clang:-ffunction-sections /clang:-fdata-sections "-I$LtlInc" "-I$dir" /O1 /clang:-Oz /DUSE_SYSTEM_SQLITE=1 $src "/Fo$obj" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "clang-cl failed for SQLite3" }
    & $MemLlvmLd /nologo /nodefaultlib /entry:main /subsystem:console /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $obj $LtlLib | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for SQLite3" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @()
    return $bin
}

function Build-WinMine {
    $dir = Join-Path $ScriptDir "winmine"
    $sdk = Resolve-RcAndSdkIncludes
    $rcArgs = @()
    if ($sdk.Um) { $rcArgs += @("/i", $sdk.Um) }
    if ($sdk.Shared) { $rcArgs += @("/i", $sdk.Shared) }
    $resFile = Join-Path $dir "winmine.res"
    $rcFile  = Join-Path $dir "winmine.rc"
    Push-Location $dir
    try {
        & $sdk.Rc @rcArgs /fo $resFile $rcFile | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "rc failed for WinMine" }
    } finally {
        Pop-Location
    }
    $mainObj = Join-Path $dir "main.obj"
    $dlgObj  = Join-Path $dir "dialog.obj"
    $cflags = @("/c", "/nologo", "/W3", "/MT", "--target=x86_64-pc-windows-msvc", "-m64", "-D_WIN64", "-D_AMD64_",
                "/clang:-fpass-plugin=$PluginDll", "/GS-", "/clang:-ffreestanding", "/clang:-fno-builtin",
                "/clang:-fno-jump-tables", "/clang:-fno-exceptions", "/clang:-fno-rtti", "/D_HAS_EXCEPTIONS=0",
                "/Gy", "/clang:-ffunction-sections", "/clang:-fdata-sections", "-I$LtlInc", "-I$dir",
                "/O1", "/clang:-Oz", "/DUNICODE", "/D_UNICODE")
    & $ClangCl @cflags (Join-Path $dir "main.c") "/Fo$mainObj" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "clang-cl main.c failed for WinMine" }
    & $ClangCl @cflags (Join-Path $dir "dialog.c") "/Fo$dlgObj" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "clang-cl dialog.c failed for WinMine" }
    $exe = Join-Path $dir "winmine.exe"
    $bin = Join-Path $dir "winmine.bin"
    & $MemLlvmLd /nologo /nodefaultlib /entry:main /subsystem:windows /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $mainObj $dlgObj $resFile $LtlLib | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for WinMine" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @()
    return $bin
}

function Build-MockCli {
    $dir = Join-Path $ScriptDir "mock_cli"
    $src = Join-Path $dir "mock_cli.c"
    $obj = Join-Path $dir "mock_cli.obj"
    $exe = Join-Path $dir "mock_cli.exe"
    $bin = Join-Path $dir "mock_cli.bin"
    & $ClangCl /c /nologo /W3 /MT "/clang:-fpass-plugin=$PluginDll" /GS- /clang:-ffreestanding /clang:-fno-builtin /clang:-fno-jump-tables /clang:-fno-exceptions /clang:-fno-rtti /D_HAS_EXCEPTIONS=0 /Gy /clang:-ffunction-sections /clang:-fdata-sections "-I$LtlInc" /O1 /clang:-Oz $src "/Fo$obj" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "clang-cl failed for Mock CLI" }
    & $MemLlvmLd /nologo /nodefaultlib /entry:main /subsystem:console /opt:ref /opt:icf /merge:.rdata=.text "/memllvm-out:$bin" /memllvm-keep-pe "/out:$exe" $obj $LtlLib | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "lld-link failed for Mock CLI" }
    Invoke-FinishExample -ExePath $exe -BinPath $bin -CleanupPaths @()
    return $bin
}

$targets = @(
    @{ Key = "box2d";    Name = "Box2D 2D Physics Engine";    Fn = { Build-Box2D } },
    @{ Key = "chip8";    Name = "CHIP-8 Virtual Machine";     Fn = { Build-Chip8 } },
    @{ Key = "doom";     Name = "Classic DOOM Game Engine";   Fn = { Build-Doom } },
    @{ Key = "imgui";    Name = "Dear ImGui DirectX 11 Demo"; Fn = { Build-ImGui } },
    @{ Key = "sqlite";   Name = "Official SQLite3 CLI Shell"; Fn = { Build-Sqlite } },
    @{ Key = "winmine";  Name = "WinMine Classic Win32 Game"; Fn = { Build-WinMine } },
    @{ Key = "mock_cli"; Name = "Mock CLI Diagnostic Stub";   Fn = { Build-MockCli } }
)

if (-not [string]::IsNullOrWhiteSpace($Target)) {
    $targets = @($targets | Where-Object { $_.Key -ieq $Target })
    if ($targets.Count -eq 0) { throw "Unknown target '$Target'" }
}

Write-Host "=======================================================================" -ForegroundColor Cyan
Write-Host "    MemLLVM Examples Suite - Zero-Python Batch Flat Binary Compiler    " -ForegroundColor Cyan
Write-Host "=======================================================================" -ForegroundColor Cyan

$totalSw = [System.Diagnostics.Stopwatch]::StartNew()
$results = [System.Collections.Generic.List[object]]::new()
$allOk = $true

foreach ($t in $targets) {
    Write-Host ("`n>>> [Building] " + $t.Name + "...") -ForegroundColor Yellow
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $binPath = & $t.Fn
        $sw.Stop()
        $sizeKb = (Get-Item $binPath).Length / 1024.0
        Write-Host (">>> [SUCCESS] {0} built in {1:F2}s ({2:F2} KB)" -f $t.Name, $sw.Elapsed.TotalSeconds, $sizeKb) -ForegroundColor Green
        $results.Add([pscustomobject]@{ Name = $t.Name; Status = "PASS"; Size = ("{0:F2} KB" -f $sizeKb); Time = ("{0:F2}s" -f $sw.Elapsed.TotalSeconds) })
    } catch {
        $sw.Stop()
        $allOk = $false
        Write-Host (">>> [FAILED] {0}: {1}" -f $t.Name, $_.Exception.Message) -ForegroundColor Red
        $results.Add([pscustomobject]@{ Name = $t.Name; Status = "FAIL"; Size = "N/A"; Time = ("{0:F2}s" -f $sw.Elapsed.TotalSeconds) })
    }
}

$totalSw.Stop()
Write-Host ""
Write-Host ("=" * 75)
Write-Host ("{0,-32} | {1,-8} | {2,-12} | {3,-8}" -f "Example Target", "Status", "Binary Size", "Time")
Write-Host ("-" * 75)
foreach ($r in $results) {
    Write-Host ("{0,-32} | {1,-8} | {2,-12} | {3,-8}" -f $r.Name, $r.Status, $r.Size, $r.Time)
}
Write-Host ("=" * 75)
Write-Host ("Total build time: {0:F2}s`n" -f $totalSw.Elapsed.TotalSeconds)

if (-not $allOk) { exit 1 }
