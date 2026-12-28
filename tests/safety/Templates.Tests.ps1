# Import only the definitions. Tests supply all source and document directories.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Fixtures.ps1')
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$scriptPath = Join-Path $root 'vs\install_vs_templates.ps1'
if (Select-String -LiteralPath $scriptPath -Pattern 'Remove-Item|Clear-VsTemplateCache') {
    throw 'Destructive cleanup in VS installer.'
}
Assert-SafeImport $scriptPath
. $scriptPath
function Get-TemplateDocuments { throw 'Unexpected user directory discovery.' }

function Assert-TemplateState {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}

Invoke-SafetyFixture {
    param($fixture)
    $usage = & $scriptPath -Help
    Assert-TemplateState ([bool]($usage -match '^Usage:.*-WhatIf')) 'Missing help or preview text.'

    $templates = Join-Path $fixture 'templates'
    foreach ($name in 'MemLLVMConsoleApp', 'MemLLVMWin32App') {
        $dir = Join-Path $templates $name
        [void][IO.Directory]::CreateDirectory($dir)
        [IO.File]::WriteAllText((Join-Path $dir 'fixture.txt'), 'plain text')
    }
    $docs = Join-Path $fixture 'Documents'
    $options = @{Source = $templates; Documents = @($docs)}
    Invoke-TemplateUpdate -Source $templates -Documents @() 3>$null
    Invoke-TemplateUpdate @options 3>$null
    Assert-TemplateState (-not (Test-Path -LiteralPath $docs)) 'Created directories for absent VS versions.'

    $target = Join-Path $docs 'Visual Studio 2022\Templates\ProjectTemplates\Visual C++'
    [void][IO.Directory]::CreateDirectory((Join-Path $docs 'Visual Studio 2022'))
    Invoke-TemplateUpdate @options -WhatIf
    Assert-TemplateState (-not (Test-Path -LiteralPath $target)) 'Preview created a template directory.'

    $legacy = Join-Path $target 'MemLLVM'
    [void][IO.Directory]::CreateDirectory($legacy)
    $oldFile = Join-Path $legacy 'notes.txt'
    $existing = Join-Path $target 'MemLLVMConsoleApp.zip'
    $owned = Join-Path $target 'MemLLVMWin32App.zip'
    $receipt = "$owned.memllvm-owner"
    [IO.File]::WriteAllText($oldFile, 'keep')
    [IO.File]::WriteAllText($existing, 'mine')
    Invoke-TemplateUpdate @options 3>$null
    Assert-TemplateState ([IO.File]::ReadAllText($existing) -ceq 'mine') 'Existing ZIP overwritten.'
    Assert-TemplateState ([IO.File]::Exists($owned) -and [IO.File]::Exists($receipt)) 'Missing managed ZIP or receipt.'
    Assert-TemplateState (-not [IO.File]::Exists("$existing.memllvm-owner")) 'Claimed unrelated ZIP.'
    Invoke-TemplateUpdate @options -Uninstall -WhatIf 3>$null
    Assert-TemplateState ([IO.File]::Exists($owned) -and [IO.File]::Exists($receipt)) 'Preview removed managed files.'

    foreach ($protectedFile in $owned, $receipt) {
        $file = [IO.FileInfo]::new($protectedFile)
        $file.IsReadOnly = $true
        try {
            Invoke-TemplateUpdate @options -Uninstall 3>$null
            Assert-TemplateState ([IO.File]::Exists($owned) -and [IO.File]::Exists($receipt)) 'Removed a read-only pair.'
        } finally {
            $file.IsReadOnly = $false
        }
    }

    $other = Join-Path $docs 'Visual Studio 18\Templates\ProjectTemplates\Visual C++'
    [void][IO.Directory]::CreateDirectory($other)
    $copied = Join-Path $other 'MemLLVMWin32App.zip'
    [IO.File]::Copy($owned, $copied)
    [IO.File]::Copy($receipt, "$copied.memllvm-owner")
    Invoke-TemplateUpdate @options -Uninstall 3>$null
    Assert-TemplateState ([IO.File]::Exists($copied)) 'Copied receipt granted ownership elsewhere.'
    Assert-TemplateState (-not ([IO.File]::Exists($owned) -or [IO.File]::Exists($receipt))) 'Managed files not removed.'
    Assert-TemplateState ([IO.File]::ReadAllText($existing) -ceq 'mine') 'Unrelated ZIP removed.'
    Assert-TemplateState ([IO.File]::ReadAllText($oldFile) -ceq 'keep') 'Legacy directory altered.'

    Invoke-TemplateUpdate @options 3>$null
    $originalReceipt = [IO.File]::ReadAllText($receipt)
    [IO.File]::WriteAllText($receipt, 'invalid')
    Invoke-TemplateUpdate @options -Uninstall 3>$null
    Assert-TemplateState ([IO.File]::Exists($owned)) 'Removed template despite damaged receipt.'
    Assert-TemplateState ([IO.File]::ReadAllText($receipt) -ceq 'invalid') 'Deleted or replaced damaged receipt.'
    [IO.File]::WriteAllText($receipt, $originalReceipt)
    [IO.File]::WriteAllText($owned, 'user edit')
    Invoke-TemplateUpdate @options 3>$null
    Invoke-TemplateUpdate @options -Uninstall 3>$null
    Assert-TemplateState ([IO.File]::ReadAllText($owned) -ceq 'user edit') 'Edited template overwritten or removed.'
    Assert-TemplateState ([IO.File]::Exists($receipt)) 'Removed receipt of edited template.'
    Write-Output 'Template ownership checks passed with isolated text fixtures.'
}
