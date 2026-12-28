# No network, packaging tools or SDK binaries. Only move plain text fixtures.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Fixtures.ps1')
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$entry = Join-Path $repo 'update.ps1'
Assert-SafeImport $entry
. $entry

function Assert-Throws([scriptblock]$Action, [string]$Pattern) {
    try { & $Action | Out-Null }
    catch {
        if ($_.Exception.Message -notlike $Pattern) { throw }
        return
    }
    throw "Expected failure: $Pattern"
}
function Write-Fixture([string]$Base, [string]$Content) {
    foreach ($name in 'bin','include','lib') { [void][IO.Directory]::CreateDirectory((Join-Path $Base $name)) }
    foreach ($name in 'bin\one.txt','lib\two.txt','include\header.txt','setup_env.ps1','update.ps1') {
        [IO.File]::WriteAllText((Join-Path $Base $name), $Content)
    }
}
function Assert-Content([string]$Path, [string]$Expected) {
    if ([IO.File]::ReadAllText($Path) -cne $Expected) { throw 'Unexpected fixture contents.' }
}

Invoke-SafetyFixture {
    param($fixture)
    $target = Join-Path $fixture 'SDK [local]'
    $source = Join-Path $fixture 'stage'
    $backup = Join-Path $fixture 'previous'
    $zip = Join-Path $fixture 'package.zip'
    $manifest = Join-Path $fixture 'hash.txt'
    $unpacked = Join-Path $fixture 'unpacked'
    Write-Fixture $target 'local'
    Write-Fixture $source 'incoming'
    [IO.File]::WriteAllText((Join-Path $target 'lib\mine.txt'), 'keep')
    [void][IO.Directory]::CreateDirectory((Join-Path $source 'include\new'))
    [IO.File]::WriteAllText((Join-Path $source 'include\new\extra.txt'), 'added')

    Assert-Throws { Assert-SdkDirectory $fixture } 'Expected an extracted*'
    $checkout = Join-Path $fixture 'checkout'
    Write-Fixture $checkout 'checkout'
    [IO.File]::WriteAllText((Join-Path $checkout '.git'), 'worktree')
    Assert-Throws { Invoke-FileUpdate $source $checkout $backup } 'Refusing to update a source checkout*'
    Assert-Content (Join-Path $checkout 'update.ps1') 'checkout'

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $badZip = Join-Path $fixture 'invalid.zip'
    $archive = [IO.Compression.ZipFile]::Open($badZip, 'Create')
    try {
        [void]$archive.CreateEntry('ordinary.txt')
        [void]$archive.CreateEntry('../escaped.txt')
    } finally { $archive.Dispose() }
    Assert-Throws { Expand-CheckedArchive $badZip $unpacked } 'Unsafe archive path*'
    if (Test-Path -LiteralPath $unpacked) { throw 'Invalid package was extracted.' }

    [IO.Compression.ZipFile]::CreateFromDirectory($source, $zip)
    [IO.File]::WriteAllText($manifest, 'bad')
    Assert-Throws { Assert-PackageHash $zip $manifest } 'Invalid SHA-256 manifest*'
    [IO.File]::WriteAllText($manifest, ('0' * 64))
    Assert-Throws { Assert-PackageHash $zip $manifest } 'SHA-256 verification failed*'
    [IO.File]::WriteAllText($manifest, ((Get-FileHash -LiteralPath $zip).Hash + ' *package.zip'))
    Assert-PackageHash $zip $manifest
    Expand-CheckedArchive $zip $unpacked

    $extra = Join-Path $unpacked 'unexpected.txt'
    [IO.File]::WriteAllText($extra, 'unknown')
    Assert-Throws { Invoke-FileUpdate $unpacked $target $backup } 'Unexpected top-level*'
    [IO.File]::Delete($extra)
    $fakeFile = Join-Path $unpacked 'docs'
    [IO.File]::WriteAllText($fakeFile, 'not a directory')
    Assert-Throws { Invoke-FileUpdate $unpacked $target $backup } 'Unexpected top-level*'
    [IO.File]::Delete($fakeFile)
    $fakeDirectory = Join-Path $unpacked 'readme.md'
    [void][IO.Directory]::CreateDirectory($fakeDirectory)
    Assert-Throws { Invoke-FileUpdate $unpacked $target $backup } 'Unexpected top-level*'
    [IO.Directory]::Delete($fakeDirectory)
    if (Test-Path -LiteralPath $backup) { throw 'Preflight created a backup.' }
    Assert-Content (Join-Path $target 'update.ps1') 'local'

    # On Windows this blocks the move *after* the old update.ps1 has been saved.
    $lock = [IO.File]::Open((Join-Path $unpacked 'update.ps1'), 'Open', 'Read', 'None')
    $failedBackup = Join-Path $fixture 'interrupted'
    try {
        Assert-Throws { Invoke-FileUpdate $unpacked $target $failedBackup } 'Update rolled back*'
    } finally { $lock.Dispose() }
    Assert-Content (Join-Path $target 'lib\mine.txt') 'keep'
    foreach ($name in 'bin\one.txt','lib\two.txt','include\header.txt','setup_env.ps1','update.ps1') {
        Assert-Content (Join-Path $target $name) 'local'
        Assert-Content (Join-Path $unpacked $name) 'incoming'
    }
    if (Test-Path -LiteralPath (Join-Path $target 'include\new')) { throw 'Rollback left a new directory.' }

    Invoke-FileUpdate $unpacked $target $backup | Out-Null
    Assert-Content (Join-Path $backup 'bin\one.txt') 'local'
    Assert-Content (Join-Path $target 'bin\one.txt') 'incoming'
    Assert-Content (Join-Path $target 'include\new\extra.txt') 'added'
    Assert-Content (Join-Path $target 'lib\mine.txt') 'keep'
    $plan = Get-Content -LiteralPath (Join-Path $backup 'plan.json') -Raw | ConvertFrom-Json
    if (@($plan | Where-Object Existed).Count -ne 5) { throw 'Incorrect backup manifest.' }
    if (Select-String -LiteralPath $entry -Pattern 'SetEnvironmentVariable|Sync-MemLLVMEnvironment') {
        throw 'Updater must not modify user settings.'
    }
    Write-Output 'Passed SDK directory, checksum, extraction, backup, overlay and rollback checks.'
}
