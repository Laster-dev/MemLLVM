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
$docsDir = [Environment]::GetFolderPath('MyDocuments')
if ([string]::IsNullOrWhiteSpace($docsDir)) {
    $docsDir = Join-Path $env:USERPROFILE "Documents"
}

$vsFolders = @("Visual Studio 2022", "Visual Studio 18", "Visual Studio 17")
$targetRoots = [System.Collections.Generic.List[string]]::new()

foreach ($name in $vsFolders) {
    $vsBase = Join-Path $docsDir $name
    if (Test-Path $vsBase) {
        $targetRoots.Add((Join-Path $vsBase "Templates\ProjectTemplates\Visual C++\MemLLVM"))
    }
}

# If no existing VS user directory was detected, default to VS 2022 and VS 18
if ($targetRoots.Count -eq 0) {
    $targetRoots.Add((Join-Path $docsDir "Visual Studio 2022\Templates\ProjectTemplates\Visual C++\MemLLVM"))
    $targetRoots.Add((Join-Path $docsDir "Visual Studio 18\Templates\ProjectTemplates\Visual C++\MemLLVM"))
}

$templateNames = @("MemLLVMConsoleApp", "MemLLVMWin32App")

if ($Uninstall) {
    foreach ($root in $targetRoots) {
        if (Test-Path $root) {
            Remove-Item -Recurse -Force $root
            Write-Host ("[+] Removed VS templates from: " + $root) -ForegroundColor Yellow
        }
    }
    exit 0
}

if (-not (Test-Path $templatesSrc)) {
    Write-Host ("[-] Template source directory not found: " + $templatesSrc) -ForegroundColor Red
    exit 1
}

foreach ($root in $targetRoots) {
    New-Item -ItemType Directory -Path $root -Force | Out-Null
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
