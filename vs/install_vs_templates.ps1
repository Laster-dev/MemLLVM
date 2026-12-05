# =======================================================================
# MemLLVM Visual Studio Project Template Installer
# Packages and installs MemLLVM Console & Win32 GUI templates for VS 2022/2026
# =======================================================================

param(
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

$scriptDir = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($scriptDir)) {
    $scriptDir = (Get-Item .).FullName
}
$templatesSrc = Join-Path $scriptDir "templates"
$docCandidates = [System.Collections.Generic.List[string]]::new()
$myDocs = [Environment]::GetFolderPath('MyDocuments')
if (-not [string]::IsNullOrWhiteSpace($myDocs)) { $docCandidates.Add($myDocs) }
if (-not [string]::IsNullOrWhiteSpace($env:USERPROFILE)) {
    $profileDocs = Join-Path $env:USERPROFILE "Documents"
    if ($docCandidates -notcontains $profileDocs) { $docCandidates.Add($profileDocs) }
}

$vsFolders = @("Visual Studio 2026", "Visual Studio 18", "Visual Studio 2022", "Visual Studio 17")
$targetRoots = [System.Collections.Generic.List[string]]::new()

foreach ($docsDir in $docCandidates) {
    foreach ($name in $vsFolders) {
        $vsBase = Join-Path $docsDir $name
        if (Test-Path $vsBase) {
            # Put zips directly under Visual C++\ (matching VS Export Template layout)
            $root = Join-Path $vsBase "Templates\ProjectTemplates\Visual C++"
            if ($targetRoots -notcontains $root) { $targetRoots.Add($root) }
        }
    }
}

# If no existing VS user directory was detected, default to VS 2022, VS 2026, and VS 18
if ($targetRoots.Count -eq 0 -and $docCandidates.Count -gt 0) {
    $defaultDocs = $docCandidates[0]
    $targetRoots.Add((Join-Path $defaultDocs "Visual Studio 2022\Templates\ProjectTemplates\Visual C++"))
    $targetRoots.Add((Join-Path $defaultDocs "Visual Studio 18\Templates\ProjectTemplates\Visual C++"))
    $targetRoots.Add((Join-Path $defaultDocs "Visual Studio 2026\Templates\ProjectTemplates\Visual C++"))
}

$templateNames = @("MemLLVMConsoleApp", "MemLLVMWin32App")

function Clear-VsTemplateCache {
    $vsRunning = Get-Process -Name "devenv" -ErrorAction SilentlyContinue
    if (-not $vsRunning -and -not [string]::IsNullOrWhiteSpace($env:LOCALAPPDATA)) {
        $vsLocalRoot = Join-Path $env:LOCALAPPDATA "Microsoft\VisualStudio"
        if (Test-Path $vsLocalRoot) {
            Get-ChildItem -Path $vsLocalRoot -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                Get-ChildItem -Path $_.FullName -Filter "ProjectTemplatesCache*" -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                    Remove-Item -Recurse -Force $_.FullName -ErrorAction SilentlyContinue
                }
            }
        }
    } elseif ($vsRunning) {
        Write-Host "[!] Visual Studio is currently running. Close/restart Visual Studio to refresh templates." -ForegroundColor Yellow
    }
}

if ($Uninstall) {
    foreach ($root in $targetRoots) {
        foreach ($tpl in $templateNames) {
            $zipPath = Join-Path $root "$tpl.zip"
            if (Test-Path $zipPath) {
                Remove-Item -Force $zipPath
                Write-Host ("[+] Removed VS template: " + $zipPath) -ForegroundColor Yellow
            }
        }
        $legacySubdir = Join-Path $root "MemLLVM"
        if (Test-Path $legacySubdir) {
            Remove-Item -Recurse -Force $legacySubdir
            Write-Host ("[+] Removed legacy VS template folder: " + $legacySubdir) -ForegroundColor Yellow
        }
    }
    Clear-VsTemplateCache
    exit 0
}

if (-not (Test-Path $templatesSrc)) {
    Write-Host ("[-] Template source directory not found: " + $templatesSrc) -ForegroundColor Red
    exit 1
}

foreach ($root in $targetRoots) {
    New-Item -ItemType Directory -Path $root -Force | Out-Null
    $legacySubdir = Join-Path $root "MemLLVM"
    if (Test-Path $legacySubdir) {
        Remove-Item -Recurse -Force $legacySubdir -ErrorAction SilentlyContinue
    }
    foreach ($tpl in $templateNames) {
        $srcDir = Join-Path $templatesSrc $tpl
        if (Test-Path $srcDir) {
            $zipOut = Join-Path $root "$tpl.zip"
            if (Test-Path $zipOut) { Remove-Item -Force $zipOut }
            Compress-Archive -Path "$srcDir\*" -DestinationPath $zipOut -Force
            Write-Host ("[+] Installed VS template: " + $zipOut) -ForegroundColor Green
        }
    }
}

Clear-VsTemplateCache
