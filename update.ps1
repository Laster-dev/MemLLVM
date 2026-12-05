# =======================================================================
# MemLLVM SDK - One-Click Auto Updater
# Fetches the latest release from GitHub and updates the local SDK in-place
# =======================================================================

param(
    [switch]$Force,
    [switch]$Help
)

$ErrorActionPreference = 'Stop'

if ($Help) {
    Write-Host "Usage: update.bat [-Force]"
    Write-Host "  -Force : Automatically proceed with update without prompting"
    exit 0
}

$currentDir = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($currentDir)) {
    $currentDir = (Get-Item .).FullName
}
$currentDir = $currentDir.TrimEnd('\')

Write-Host "=======================================================================" -ForegroundColor Cyan
Write-Host "              MemLLVM SDK - One-Click Auto Updater                     " -ForegroundColor Cyan
Write-Host "=======================================================================" -ForegroundColor Cyan
Write-Host ""
Write-Host ("[+] Local SDK Directory : " + $currentDir) -ForegroundColor Green

$repo = "Laster-dev/MemLLVM"
$latestReleaseApi = "https://api.github.com/repos/$repo/releases/latest"
$directDownloadUrl = "https://github.com/$repo/releases/latest/download/MemLLVM-SDK-windows-x64.zip"
$directSha256Url = "https://github.com/$repo/releases/latest/download/MemLLVM-SDK-windows-x64.zip.sha256"

Write-Host "[*] Checking for the latest release on GitHub..." -ForegroundColor Yellow

$latestTag = "latest"
$releaseTitle = ""
$releaseDate = ""

try {
    $headers = @{
        'User-Agent' = 'MemLLVM-SDK-Updater'
        'Accept'     = 'application/vnd.github.v3+json'
    }
    $releaseInfo = Invoke-RestMethod -Uri $latestReleaseApi -Headers $headers -TimeoutSec 10 -ErrorAction Stop
    if ($releaseInfo) {
        $latestTag = $releaseInfo.tag_name
        $releaseTitle = $releaseInfo.name
        $releaseDate = $releaseInfo.published_at
    }
} catch {
    # If API hits unauthenticated rate limit or timeout, fallback to query via HTTP redirect
    Write-Host "[!] Note: GitHub API query rate-limited or timed out. Falling back to direct release endpoint." -ForegroundColor Gray
    try {
        $wr = [System.Net.WebRequest]::Create("https://github.com/$repo/releases/latest")
        $wr.AllowAutoRedirect = $false
        $resp = $wr.GetResponse()
        $loc = $resp.GetResponseHeader("Location")
        $resp.Close()
        if ($loc -match 'releases/tag/([^/]+)') {
            $latestTag = $matches[1]
        }
    } catch {
        # Proceed with 'latest' default
    }
}

Write-Host ("[+] Latest Version Found: " + $latestTag) -ForegroundColor Green
if ($releaseTitle) {
    Write-Host ("[+] Release Title      : " + $releaseTitle) -ForegroundColor Green
}
if ($releaseDate) {
    Write-Host ("[+] Published Date     : " + $releaseDate) -ForegroundColor Gray
}
Write-Host ""

if (-not $Force -and [Environment]::UserInteractive) {
    $confirm = Read-Host "Proceed to download and overwrite local SDK with $latestTag? [Y/n]"
    if (-not [string]::IsNullOrWhiteSpace($confirm) -and ($confirm -match '^[nN]')) {
        Write-Host "[-] Update cancelled by user." -ForegroundColor Yellow
        exit 0
    }
}

$tempBase = [System.IO.Path]::GetTempPath()
$randId = [System.Guid]::NewGuid().ToString().Substring(0, 8)
$tempZip = Join-Path $tempBase "MemLLVM-SDK-update-$randId.zip"
$tempSha = Join-Path $tempBase "MemLLVM-SDK-update-$randId.zip.sha256"
$tempExtractDir = Join-Path $tempBase "MemLLVM-SDK-unpack-$randId"

function Invoke-DownloadFile {
    param(
        [string]$Url,
        [string]$OutPath
    )
    $cmd = Get-Command curl.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        & $cmd.Source -f -L --progress-bar -o $OutPath $Url
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $OutPath)) {
            throw "curl download failed ($Url) with exit code $LASTEXITCODE"
        }
    } else {
        [System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12 -bor [System.Net.SecurityProtocolType]::Tls13
        $webClient = New-Object System.Net.WebClient
        $webClient.Headers.Add("User-Agent", "MemLLVM-SDK-Updater")
        $webClient.DownloadFile($Url, $OutPath)
    }
}

function Sync-MemLLVMEnvironment {
    param([string]$SdkDir)
    $oldDir = [Environment]::GetEnvironmentVariable('MEMLLVM_DIR', 'User')
    $oldLLVMDir = [Environment]::GetEnvironmentVariable('LLVMInstallDir', 'User')
    $oldPathStr = [Environment]::GetEnvironmentVariable('PATH', 'User')
    if ([string]::IsNullOrWhiteSpace($oldPathStr)) { $oldPathStr = '' }
    $pathParts = @($oldPathStr -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })

    [Environment]::SetEnvironmentVariable('MEMLLVM_DIR', $SdkDir, 'User')

    $newBin = Join-Path $SdkDir 'bin'
    $newTools = Join-Path $SdkDir 'Tools'
    $toolchainDir = Join-Path $SdkDir 'toolchain'
    $toolchainBin = Join-Path $toolchainDir 'bin'
    $hasBundledToolchain = (Test-Path (Join-Path $toolchainBin 'clang-cl.exe'))
    if (-not $hasBundledToolchain -and (Test-Path (Join-Path $newBin 'clang-cl.exe'))) {
        $toolchainDir = $SdkDir
        $toolchainBin = $newBin
        $hasBundledToolchain = $true
    }
    if ($hasBundledToolchain) {
        [Environment]::SetEnvironmentVariable('LLVMInstallDir', $toolchainDir, 'User')
    }

    $cleanedPath = [System.Collections.Generic.List[string]]::new()
    foreach ($entry in $pathParts) {
        $p = $entry.TrimEnd('\')
        $isMatchOld = ($oldDir -and ($p.StartsWith($oldDir, [StringComparison]::OrdinalIgnoreCase)))
        $isMatchOldLLVM = ($oldLLVMDir -and ($p.StartsWith($oldLLVMDir, [StringComparison]::OrdinalIgnoreCase)))
        $isMatchNew = ($p.StartsWith($SdkDir, [StringComparison]::OrdinalIgnoreCase))
        $isGenericMemLLVM = ($p -match '\\MemLLVM(-SDK.*)?\\(bin|Tools|toolchain\\bin)$')
        if (-not ($isMatchOld -or $isMatchOldLLVM -or $isMatchNew -or $isGenericMemLLVM)) {
            $cleanedPath.Add($entry)
        }
    }

    if (Test-Path $newTools) { $cleanedPath.Insert(0, $newTools) }
    if (Test-Path $newBin)   { $cleanedPath.Insert(0, $newBin) }
    if ($hasBundledToolchain -and (Test-Path $toolchainBin)) {
        $cleanedPath.Insert(0, $toolchainBin)
    }

    [Environment]::SetEnvironmentVariable('PATH', ($cleanedPath -join ';'), 'User')
}

try {
    Write-Host ""
    Write-Host "[*] Downloading latest MemLLVM-SDK package and SHA-256 manifest from GitHub..." -ForegroundColor Cyan
    Write-Host ("    URL: " + $directDownloadUrl) -ForegroundColor Gray

    Invoke-DownloadFile -Url $directDownloadUrl -OutPath $tempZip
    Invoke-DownloadFile -Url $directSha256Url -OutPath $tempSha

    $shaContent = (Get-Content -Path $tempSha -Raw -ErrorAction Stop).Trim()
    if ($shaContent -notmatch '^(?<hash>[0-9a-fA-F]{64})(?:\s+\*?.+)?$') {
        throw "Invalid SHA-256 manifest format in downloaded checksum file."
    }
    $expectedHash = $matches['hash'].ToLowerInvariant()
    $actualHash = (Get-FileHash -Path $tempZip -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actualHash -ne $expectedHash) {
        throw "SHA-256 verification failed! Expected $expectedHash, got $actualHash. Aborting before extraction."
    }
    Write-Host ("[+] SHA-256 verified: " + $actualHash) -ForegroundColor Green

    $zipSize = (Get-Item $tempZip).Length / 1MB
    Write-Host ("[+] Download completed successfully! ($([math]::Round($zipSize, 2)) MB)") -ForegroundColor Green

    Write-Host "[*] Extracting package..." -ForegroundColor Cyan
    if (Test-Path $tempExtractDir) { Remove-Item -Recurse -Force $tempExtractDir }
    New-Item -ItemType Directory -Path $tempExtractDir -Force | Out-Null
    Expand-Archive -Path $tempZip -DestinationPath $tempExtractDir -Force

    # If the zip has a single root subdirectory, navigate into it
    $subDirs = Get-ChildItem -Path $tempExtractDir -Directory
    $files = Get-ChildItem -Path $tempExtractDir -File
    $sourceDir = $tempExtractDir
    if ($subDirs.Count -eq 1 -and $files.Count -eq 0) {
        $sourceDir = $subDirs[0].FullName
    }

    Write-Host "[*] Overwriting local SDK directory with updated files..." -ForegroundColor Cyan

    # Copy / update all files from sourceDir to currentDir
    $items = Get-ChildItem -Path $sourceDir
    foreach ($item in $items) {
        $destPath = Join-Path $currentDir $item.Name
        if ($item.PSIsContainer) {
            # Directory: copy recursively
            Copy-Item -Path $item.FullName -Destination $currentDir -Recurse -Force
        } else {
            # File: overwrite
            Copy-Item -Path $item.FullName -Destination $destPath -Force
        }
    }

    Write-Host "[+] Local SDK files updated successfully!" -ForegroundColor Green

    # Apply environment variable updates using the already-trusted updater logic
    # instead of executing the freshly extracted setup_env.ps1.
    Write-Host ""
    Write-Host "[*] Synchronizing environment variables..." -ForegroundColor Cyan
    Sync-MemLLVMEnvironment -SdkDir $currentDir
    Write-Host "[+] Environment variables synchronized!" -ForegroundColor Green

    Write-Host ""
    Write-Host "=======================================================================" -ForegroundColor Cyan
    Write-Host ("[SUCCESS] MemLLVM SDK successfully updated to version: " + $latestTag) -ForegroundColor Green
    Write-Host "=======================================================================" -ForegroundColor Cyan
} catch {
    Write-Host ""
    Write-Host ("[-] Update failed: " + $_.Exception.Message) -ForegroundColor Red
    exit 1
} finally {
    # Clean up temporary zip, checksum, and unpack folder
    if (Test-Path $tempZip) {
        Remove-Item -Force $tempZip -ErrorAction SilentlyContinue
    }
    if (Test-Path $tempSha) {
        Remove-Item -Force $tempSha -ErrorAction SilentlyContinue
    }
    if (Test-Path $tempExtractDir) {
        Remove-Item -Recurse -Force $tempExtractDir -ErrorAction SilentlyContinue
    }
}

Write-Host ""
if ([Environment]::UserInteractive) {
    Read-Host "Press Enter to exit..."
}
