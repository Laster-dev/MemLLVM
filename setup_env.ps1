# Only register the SDK location. Never infer ownership from a path prefix.
[CmdletBinding(SupportsShouldProcess)]
param(
    [Alias('u','-uninstall')][switch]$Uninstall,
    [Alias('h','-help')][switch]$Help,
    [Parameter(Position=0)][ValidateSet('/u','/?')][string]$Option
)

if ($Help -or $Option -eq '/?') {
    Write-Output 'Usage: setup_env.bat [-Uninstall] [-WhatIf] [-Confirm] [-Help]'
    Write-Output 'Registers MEMLLVM_DIR only when unset. Uninstall removes only this registration.'
    Write-Output 'PATH, LLVMInstallDir, templates, caches and SDK files are left untouched.'
    exit 0
}

function Open-RegistrationKey([string]$SubKey) {
    [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($SubKey)
}

function Read-RegistrationString([string]$SubKey, [string]$Name) {
    $key = Open-RegistrationKey $SubKey
    if ($null -eq $key) { return }
    try {
        if ($key.GetValueNames() -notcontains $Name) { return }
        # A changed type is a user edit even if it displays the same path.
        # Do not expand variables or let array-valued registry data enter comparisons.
        if ($key.GetValueKind($Name) -ne [Microsoft.Win32.RegistryValueKind]::String) {
            throw "Unexpected registry type for $Name. Nothing changed."
        }
        $value = $key.GetValue($Name, $null, 'DoNotExpandEnvironmentNames')
        if ($value -isnot [string]) { throw "Unable to read $Name safely. Nothing changed." }
        return $value
    } finally { $key.Dispose() }
}

function Get-RegistrationOwner {
    Read-RegistrationString 'Software\MemLLVM' 'DirectoryOwnerV1'
}

function Set-RegistrationOwner($Value) {
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\MemLLVM')
    try {
        if ($null -eq $Value) { $key.DeleteValue('DirectoryOwnerV1', $false) }
        else { $key.SetValue('DirectoryOwnerV1', $Value) }
    } finally { $key.Dispose() }
}

function Get-DirectorySetting {
    Read-RegistrationString 'Environment' 'MEMLLVM_DIR'
}

function Get-InheritedSetting {
    $env:MEMLLVM_DIR
}

function Set-DirectorySetting($Value) {
    [Environment]::SetEnvironmentVariable('MEMLLVM_DIR', $Value, 'User')
}

function Update-DirectoryRegistration {
    [CmdletBinding(SupportsShouldProcess)]
    param([string]$Root, [switch]$Remove)

    $current = Get-DirectorySetting
    $owner = Get-RegistrationOwner
    if ($Remove) {
        if ($owner -ine $Root) {
            Write-Output 'No registration owned by this directory. Nothing changed.'
            return
        }
        if ($current -cne $owner) {
            if ($PSCmdlet.ShouldProcess('Stale ownership record', 'Forget registration')) {
                Set-RegistrationOwner $null
                Write-Output 'The setting has changed. Kept its current value.'
            }
            return
        }
        if ($PSCmdlet.ShouldProcess('User MEMLLVM_DIR', 'Remove this registration')) {
            Set-DirectorySetting $null
            Set-RegistrationOwner $null
            Write-Output 'Removed the SDK directory registration.'
        }
        return
    }

    if ($null -ne $owner -and $owner -ine $Root) {
        throw 'Another SDK directory owns the registration. Nothing changed.'
    }
    if ($null -ne $current -or $null -ne (Get-InheritedSetting)) {
        if ($current -ieq $Root) {
            Write-Output 'The directory is already registered. Ownership unchanged.'
            return
        }
        throw 'MEMLLVM_DIR is already set. Existing settings were preserved.'
    }
    if ($PSCmdlet.ShouldProcess('User MEMLLVM_DIR', 'Register this SDK directory')) {
        Set-RegistrationOwner $Root
        try { Set-DirectorySetting $Root }
        catch {
            Set-RegistrationOwner $owner
            throw
        }
        Write-Output 'Registered the SDK directory. Open a new terminal to see the change.'
    }
}

if ($MyInvocation.InvocationName -eq '.') { return }
$ErrorActionPreference = 'Stop'
Update-DirectoryRegistration -Root $PSScriptRoot -Remove:($Uninstall -or $Option -eq '/u')
