# =======================================================================
# MemLLVM Visual Studio Project Template Installer
# Packages and installs MemLLVM Console & Win32 GUI templates for VS 2022/2026
# =======================================================================

[CmdletBinding(SupportsShouldProcess)]
param(
    [switch]$Uninstall,
    [switch]$Help
)

if ($Help) {
    Write-Output 'Usage: install_vs_templates.bat [-Uninstall] [-WhatIf] [-Confirm] [-Help]'
    Write-Output 'Existing templates are preserved. Removal requires an unchanged ZIP and its receipt from this location.'
    return
}

function Get-TemplateReceipt {
    param([string]$Source, [string]$Destination)

    # Bind the receipt to both locations and the contents without storing personal paths.
    $hash = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
    $record = $Source.ToUpperInvariant() + '|' + $Destination.ToUpperInvariant() + '|' + $hash
    $digest = [System.Security.Cryptography.SHA256]::Create()
    try {
        [Convert]::ToBase64String($digest.ComputeHash([Text.Encoding]::UTF8.GetBytes($record)))
    } finally {
        $digest.Dispose()
    }
}

function Update-TemplateDirectory {
    [CmdletBinding(SupportsShouldProcess)]
    param([string]$Source, [string]$Destination, [switch]$Uninstall)

    # Do not follow a redirected target or touch an older installation's subdirectory.
    for ($dir = [IO.DirectoryInfo]::new($Destination); $null -ne $dir; $dir = $dir.Parent) {
        if ($dir.Exists -and ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            Write-Warning 'Skipping redirected template directory.'
            return
        }
    }

    foreach ($name in 'MemLLVMConsoleApp', 'MemLLVMWin32App') {
        $zip = Join-Path $Destination "$name.zip"
        $receipt = "$zip.memllvm-owner"
        if ($Uninstall) {
            if (-not (Test-Path -LiteralPath $zip)) { continue }
            $archive = [IO.FileInfo]::new($zip)
            $owner = [IO.FileInfo]::new($receipt)
            $protected = [IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::ReadOnly
            # A Base64 SHA-256 receipt is exactly 44 ASCII bytes.
            if (-not $archive.Exists -or -not $owner.Exists -or
                (($archive.Attributes -bor $owner.Attributes) -band $protected) -or
                $owner.Length -ne 44 -or
                [IO.File]::ReadAllText($receipt) -cne (Get-TemplateReceipt $Source $zip)) {
                Write-Warning "Keeping unrecognized or modified template: $name"
                continue
            }
            if (-not $PSCmdlet.ShouldProcess($zip, 'Remove template and receipt')) { continue }
            [IO.File]::Delete($zip)
            [IO.File]::Delete($receipt)
            Write-Host "Removed template: $name"
            continue
        }

        $srcDir = Join-Path $Source $name
        if (-not (Test-Path -LiteralPath $srcDir -PathType Container)) { continue }
        if ((Test-Path -LiteralPath $zip) -or (Test-Path -LiteralPath $receipt)) {
            Write-Warning "Keeping existing template or receipt: $name"
            continue
        }
        $files = @(Get-ChildItem -LiteralPath $srcDir)
        if (-not $files.Count) { continue }
        if (-not $PSCmdlet.ShouldProcess($zip, 'Install template and receipt')) { continue }
        [void][IO.Directory]::CreateDirectory($Destination)
        # No -Force. An interrupted install without a receipt must be left alone.
        Compress-Archive -LiteralPath $files.FullName -DestinationPath $zip
        $bytes = [Text.Encoding]::ASCII.GetBytes((Get-TemplateReceipt $Source $zip))
        $stream = [IO.File]::Open($receipt, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
        try {
            $stream.Write($bytes, 0, $bytes.Length)
        } finally {
            $stream.Dispose()
        }
        Write-Host "Installed template: $name"
    }
}

function Get-TemplateDocuments {
    $myDocs = [Environment]::GetFolderPath('MyDocuments')
    if (-not [string]::IsNullOrWhiteSpace($myDocs)) { $myDocs }
    if (-not [string]::IsNullOrWhiteSpace($env:USERPROFILE)) {
        $profileDocs = Join-Path $env:USERPROFILE 'Documents'
        if ($profileDocs -ne $myDocs) { $profileDocs }
    }
}

function Invoke-TemplateUpdate {
    [CmdletBinding(SupportsShouldProcess)]
    param(
        [Parameter(Mandatory)][string]$Source,
        [Parameter(Mandatory)][AllowEmptyCollection()][string[]]$Documents,
        [switch]$Uninstall
    )

    if (-not $Uninstall -and -not (Test-Path -LiteralPath $Source -PathType Container)) {
        throw 'Template source directory not found.'
    }
    $targetRoots = [System.Collections.Generic.List[string]]::new()
    foreach ($docsDir in $Documents) {
        foreach ($name in 'Visual Studio 2026', 'Visual Studio 18', 'Visual Studio 2022', 'Visual Studio 17') {
            $vsBase = Join-Path $docsDir $name
            if (Test-Path -LiteralPath $vsBase -PathType Container) {
                $root = Join-Path $vsBase 'Templates\ProjectTemplates\Visual C++'
                if ($targetRoots -notcontains $root) { $targetRoots.Add($root) }
            }
        }
    }
    if ($targetRoots.Count -eq 0) {
        Write-Warning 'No Visual Studio user directory found. No changes made.'
    }
    foreach ($root in $targetRoots) {
        Update-TemplateDirectory -Source $Source -Destination $root -Uninstall:$Uninstall
    }
}

if ($MyInvocation.InvocationName -eq '.') { return }
$ErrorActionPreference = 'Stop'
Invoke-TemplateUpdate -Source (Join-Path $PSScriptRoot 'templates') -Documents @(Get-TemplateDocuments) -Uninstall:$Uninstall
