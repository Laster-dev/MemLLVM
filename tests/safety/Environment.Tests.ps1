# Dot-source definitions only. Replace all registry/environment adapters with in-memory fakes.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Fixtures.ps1')
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$entry = Join-Path $repo 'setup_env.ps1'
Assert-SafeImport $entry
. $entry
$state = @{
    Current = $null; Owner = $null; Inherited = $null; Fail = $false; Writes = 0
    CurrentKind = 'String'; OwnerKind = 'String'; OpenKeys = 0
}
function Open-RegistrationKey([string]$SubKey) {
    switch ($SubKey) {
        'Environment' { $name = 'MEMLLVM_DIR'; $field = 'Current' }
        'Software\MemLLVM' { $name = 'DirectoryOwnerV1'; $field = 'Owner' }
        default { throw 'Unexpected registry key.' }
    }
    $state.OpenKeys++
    $key = [pscustomobject]@{ Name = $name; Value = $state[$field]; Kind = $state[$field + 'Kind'] }
    $key | Add-Member ScriptMethod GetValueNames { if ($null -ne $this.Value) { $this.Name } }
    $key | Add-Member ScriptMethod GetValueKind { [Microsoft.Win32.RegistryValueKind]$this.Kind }
    $key | Add-Member ScriptMethod GetValue {
        if ($args[0] -ne $this.Name -or $args[2] -ne 'DoNotExpandEnvironmentNames') {
            throw 'Unexpected registry read.'
        }
        $this.Value
    }
    $key | Add-Member ScriptMethod Dispose { $state.OpenKeys-- }
    $key
}
function Get-InheritedSetting { $state.Inherited }
function Set-DirectorySetting($Value) {
    if ($state.Fail) { throw 'Synthetic write failure' }
    $state.Current = $Value
    $state.Writes++
}
function Set-RegistrationOwner($Value) {
    $state.Owner = $Value
    $state.Writes++
}
function Assert-State($Expected, $Owner, [int]$Writes) {
    if ($state.OpenKeys -ne 0) { throw 'Registry handle leaked.' }
    if ($state.Current -cne $Expected -or $state.Owner -cne $Owner -or $state.Writes -ne $Writes) {
        throw "Unexpected registration state after $Writes expected writes."
    }
}
function Assert-Refused([string]$Message, [switch]$Remove) {
    try { Update-DirectoryRegistration $sdk -Remove:$Remove | Out-Null }
    catch {
        if ($_.Exception.Message -notlike $Message) { throw }
        return
    }
    throw 'Expected the registration to fail.'
}

$sdk = 'D:\SDK'
Update-DirectoryRegistration $sdk -WhatIf
Assert-State $null $null 0
$state.Inherited = 'D:\LLVM'
Assert-Refused 'MEMLLVM_DIR is already set*'
Assert-State $null $null 0
$state.Inherited = $null

# Never claim a pre-existing setting, even one identical to the proposed value.
foreach ($other in 'D:\SDK-old', 'D:\SDK\bin', 'D:\LLVM2', '%PROFILE%\SDK', $sdk) {
    $state.Current = $other
    if ($other -eq $sdk) { Update-DirectoryRegistration $sdk | Out-Null }
    else { Assert-Refused 'MEMLLVM_DIR is already set*' }
    Update-DirectoryRegistration $sdk -Remove | Out-Null
    Assert-State $other $null 0
}

$state.Current = $null
$state.Fail = $true
Assert-Refused 'Synthetic write failure'
Assert-State $null $null 2
$state.Fail = $false
Update-DirectoryRegistration $sdk | Out-Null
Update-DirectoryRegistration $sdk | Out-Null
Update-DirectoryRegistration 'D:\SDK-old' -Remove | Out-Null
Update-DirectoryRegistration $sdk -Remove -WhatIf
Assert-State $sdk $sdk 4
foreach ($field in 'CurrentKind','OwnerKind') {
    foreach ($kind in 'ExpandString','MultiString','Binary') {
        $state[$field] = $kind
        Assert-Refused 'Unexpected registry type*' -Remove
        Assert-Refused 'Unexpected registry type*'
        Assert-State $sdk $sdk 4
    }
    $state[$field] = 'String'
}
Update-DirectoryRegistration $sdk -Remove | Out-Null
Assert-State $null $null 6
Update-DirectoryRegistration $sdk | Out-Null
$state.Current = 'D:\my-own-sdk'
Update-DirectoryRegistration $sdk -Remove | Out-Null
Assert-State 'D:\my-own-sdk' $null 9

# The only permitted environment write is the project-specific user variable.
$writes = @(Select-String -LiteralPath $entry -Pattern 'SetEnvironmentVariable\(')
if ($writes.Count -ne 1 -or $writes[0].Line -notmatch "SetEnvironmentVariable\('MEMLLVM_DIR', .+, 'User'\)") {
    throw 'Unexpected environment write in setup.'
}
if (Select-String -LiteralPath $entry -Pattern 'Remove-Item|Expand-Archive|install_vs_templates|Start-Process') {
    throw 'Setup must not change caches, extract tools or invoke another installer.'
}
Write-Output 'Passed directory ownership, preview, conflicts, rollback and removal checks.'
