# The updater applies only to extracted SDKs. Never update a checkout or
# change user settings, even on a forced update.
[CmdletBinding()]
param(
    [switch]$Force,
    [Alias('h','-help')][switch]$Help,
    [switch]$WhatIf,
    [Parameter(Position=0)][ValidateSet('/?')][string]$Option
)

if ($Help -or $Option -eq '/?') {
    Write-Output 'Usage: update.bat [-WhatIf] [-Force] [-Help]'
    Write-Output 'Checks an extracted SDK, then prompts before updating. -Force skips only that prompt.'
    Write-Output '-WhatIf checks the local target without downloads or changes.'
    Write-Output 'Replaced files are backed up beside the SDK. User settings are never changed.'
    exit 0
}

# The minimum SDK layout and the optional overlay share one list of paths.
function Get-SdkLayout {
    @{
        RequiredDirectories = @('bin','lib','include')
        RequiredFiles = @('setup_env.ps1','update.ps1')
        OptionalDirectories = @('Tools','toolchain','vs','docs')
        OptionalFiles = @('readme.md','readme_zh.md','COMPATIBILITY.md','THIRD_PARTY_NOTICES.md',
            'setup_env.bat','uninstall.bat','update.bat')
    }
}

function Assert-SdkDirectory([string]$Root) {
    $folder = Get-Item -LiteralPath $Root -Force
    if (-not $folder.Parent) { throw 'Refusing to update a filesystem root.' }
    while ($folder) {
        if ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'Refusing to update through a redirected directory.'
        }
        if (Test-Path -LiteralPath (Join-Path $folder.FullName '.git')) {
            throw 'Refusing to update a source checkout. No SDK files were changed.'
        }
        $folder = $folder.Parent
    }
    $layout = Get-SdkLayout
    foreach ($name in $layout.RequiredDirectories) {
        if (-not (Test-Path -LiteralPath (Join-Path $Root $name) -PathType Container)) {
            throw 'Expected an extracted SDK directory.'
        }
    }
    foreach ($name in $layout.RequiredFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $Root $name) -PathType Leaf)) {
            throw 'Incomplete SDK layout.'
        }
    }
}

function Assert-PackageHash([string]$Package, [string]$Manifest) {
    $shaContent = (Get-Content -LiteralPath $Manifest -Raw -ErrorAction Stop).Trim()
    if ($shaContent -notmatch '^(?<hash>[0-9a-fA-F]{64})(?:\s+\*?.+)?$') {
        throw "Invalid SHA-256 manifest format in downloaded checksum file."
    }
    $expectedHash = $matches['hash'].ToLowerInvariant()
    $actualHash = (Get-FileHash -LiteralPath $Package -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actualHash -ne $expectedHash) {
        throw "SHA-256 verification failed! Expected $expectedHash, got $actualHash. Aborting before extraction."
    }
}

function Expand-CheckedArchive([string]$Archive, [string]$Destination) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName.Replace('\','/').TrimEnd('/')
            if (-not $name -or $name -match '[:\x00-\x1f]|(^|/)(\.git|\.{1,2}|[^/]*[. ]|)(/|$)') {
                throw 'Unsafe archive path. Update cancelled.'
            }
        }
    } finally { $zip.Dispose() }
    [IO.Compression.ZipFile]::ExtractToDirectory($Archive, $Destination)
}

# Inspect the entire overlay before the first write. Never traverse a junction,
# replace a directory with a file, or erase local files absent from the package.
function Get-UpdatePlan([string]$Source, [string]$Target, [string]$Relative = '') {
    $destDir = Join-Path $Target $Relative
    if (Test-Path -LiteralPath (Join-Path $destDir '.git')) { throw 'Nested checkout in update path.' }
    if (-not $Relative) {
        $layout = Get-SdkLayout
        $directories = $layout.RequiredDirectories + $layout.OptionalDirectories
        $files = $layout.RequiredFiles + $layout.OptionalFiles
    }
    foreach ($item in Get-ChildItem -LiteralPath (Join-Path $Source $Relative) -Force) {
        if (-not $Relative) {
            $allowed = if ($item.PSIsContainer) { $directories } else { $files }
            if ($item.Name -notin $allowed) { throw 'Unexpected top-level SDK content or type.' }
        }
        $name = if ($Relative) { Join-Path $Relative $item.Name } else { $item.Name }
        $dest = Join-Path $Target $name
        $exists = Test-Path -LiteralPath $dest
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Redirected package entry.' }
        if ($exists) {
            $old = Get-Item -LiteralPath $dest -Force
            if (($old.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                ($old.PSIsContainer -ne $item.PSIsContainer)) { throw 'Unsafe SDK destination.' }
        }
        if (-not $item.PSIsContainer -or -not $exists) {
            [pscustomobject]@{ Path = $name; Directory = $item.PSIsContainer; Existed = $exists }
        }
        if ($item.PSIsContainer) { Get-UpdatePlan $Source $Target $name }
    }
}

function Invoke-FileUpdate([string]$Source, [string]$Target, [string]$Backup) {
    Assert-SdkDirectory $Target
    Assert-SdkDirectory $Source
    $plan = @(Get-UpdatePlan $Source $Target)
    if (Test-Path -LiteralPath $Backup) { throw 'The backup path is already in use.' }
    [void][IO.Directory]::CreateDirectory($Backup)
    Write-Output ("Backup directory: " + $Backup)
    $plan | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Backup 'plan.json') -Encoding UTF8
    $changes = [Collections.Generic.Stack[object]]::new()
    try {
        foreach ($item in $plan) {
            $dest = Join-Path $Target $item.Path
            if ($item.Directory) {
                [void][IO.Directory]::CreateDirectory($dest)
                $changes.Push($item)
                continue
            }
            if ($item.Existed) {
                $saved = Join-Path $Backup $item.Path
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($saved))
                [IO.File]::Move($dest, $saved)
            }
            $changes.Push($item)
            [IO.File]::Move((Join-Path $Source $item.Path), $dest)
        }
    } catch {
        $failure = $_
        $incomplete = $false
        foreach ($item in $changes) {
            try {
                $dest = Join-Path $Target $item.Path
                if ($item.Directory) {
                    [IO.Directory]::Delete($dest, $false) # Empty directories only.
                    continue
                }
                $staged = Join-Path $Source $item.Path
                if (-not [IO.File]::Exists($staged)) { [IO.File]::Move($dest, $staged) }
                if ($item.Existed) { [IO.File]::Move((Join-Path $Backup $item.Path), $dest) }
            } catch { $incomplete = $true }
        }
        if ($incomplete) { throw "Rollback incomplete. Preserve the backup at $Backup. $failure" }
        throw "Update rolled back. $failure"
    }
}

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

# Local policy is evaluated before entering the code that can access the network.
function Invoke-SdkUpdate {
    param([string]$Root, [switch]$Force, [switch]$WhatIf)

    Assert-SdkDirectory $Root
    if ($WhatIf) {
        Write-Output 'Target layout accepted. No download, backup or file changes made.'
        return
    }
    Invoke-OnlineUpdate -CurrentDir $Root -Force:$Force
}

function Invoke-OnlineUpdate {
    param([string]$CurrentDir, [switch]$Force)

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

    if (-not $Force) {
        if (-not [Environment]::UserInteractive) { throw 'Update needs explicit confirmation.' }
        $confirm = Read-Host 'Back up and replace files in this SDK? [y/N]'
        if ($confirm -notmatch '^(y|yes)$') {
            Write-Output 'Update cancelled.'
            return
        }
    }

    # Keep moves on one volume. Only the unique staging tree is disposable.
    $parent = [IO.Directory]::GetParent($currentDir).FullName
    $id = [Guid]::NewGuid().ToString('N')
    $work = Join-Path $parent ".memllvm-update-$id"
    $backup = Join-Path $parent "MemLLVM-backup-$id"
    $tempZip = Join-Path $work 'package.zip'
    $tempSha = Join-Path $work 'package.sha256'
    $tempExtractDir = Join-Path $work 'unpacked'
    [void](New-Item -ItemType Directory -Path $work)
    try {
        Write-Host ""
        Write-Host "[*] Downloading latest MemLLVM-SDK package and SHA-256 manifest from GitHub..." -ForegroundColor Cyan
        Write-Host ("    URL: " + $directDownloadUrl) -ForegroundColor Gray

        Invoke-DownloadFile -Url $directDownloadUrl -OutPath $tempZip
        Invoke-DownloadFile -Url $directSha256Url -OutPath $tempSha

        Assert-PackageHash $tempZip $tempSha

        Expand-CheckedArchive $tempZip $tempExtractDir
        $items = @(Get-ChildItem -LiteralPath $tempExtractDir -Force)
        $sourceDir = $tempExtractDir
        if ($items.Count -eq 1 -and $items[0].PSIsContainer) { $sourceDir = $items[0].FullName }
        Invoke-FileUpdate $sourceDir $currentDir $backup
        Write-Output 'Update completed. Keep the backup until local changes have been reviewed.'
    } finally {
        $stage = Get-Item -LiteralPath $work -Force -ErrorAction SilentlyContinue
        if ($stage -and $stage.Parent.FullName -eq $parent -and $stage.Name -ceq ".memllvm-update-$id" -and
            -not ($stage.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            Remove-Item -LiteralPath $stage.FullName -Recurse -Force -ErrorAction Continue
        }
    }
}

if ($MyInvocation.InvocationName -eq '.') { return }
$ErrorActionPreference = 'Stop'
Invoke-SdkUpdate -Root $PSScriptRoot -Force:$Force -WhatIf:$WhatIf
