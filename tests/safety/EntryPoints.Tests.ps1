# Only help and parameter binding run via the real entry points.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Fixtures.ps1')
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
foreach ($name in 'setup_env','update','vs\install_vs_templates') {
    $file = Join-Path $repo "$name.ps1"
    $tokens = $null
    $errors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($file, [ref]$tokens, [ref]$errors)
    if ($errors.Count) { throw "PowerShell parse error in $name." }
    $first = $ast.EndBlock.Statements[0]
    if ($first -isnot [Management.Automation.Language.IfStatementAst] -or
        $first.Clauses[0].Item1.Extent.Text -notmatch '^\$Help\b') {
        throw "Help must be handled before other statements in $name."
    }
    $commands = $first.FindAll({ param($node) $node -is [Management.Automation.Language.CommandAst] }, $true)
    foreach ($command in $commands) {
        if ($command.GetCommandName() -ne 'Write-Output') { throw "Unexpected help command in $name." }
    }
    $usage = & $file -Help
    if (-not ($usage -match '^Usage:')) { throw "Missing help for $name." }
}

foreach ($name in 'setup_env','uninstall','update','vs\install_vs_templates') {
    $file = Join-Path $repo "$name.bat"
    if (Select-String -LiteralPath $file -Pattern '\b(cd|chcp|pause|title|Bypass)\b') {
        throw "Unexpected console changes in $name."
    }
    $usage = & $file -Help
    if ($LASTEXITCODE -ne 0 -or -not ($usage -match '^Usage:')) { throw "Failed to forward -Help in $name." }
    # Parameter binding must fail before an entry point can make any changes.
    # Check the status observed by the caller, including cmd.exe's batch exit code.
    $prior = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $null = & $file -InvalidSafetyTestParameter 2>&1
        if ($LASTEXITCODE -eq 0) { throw "Lost the failure exit code in $name." }
    } finally { $ErrorActionPreference = $prior }
}

Assert-SafeImport (Join-Path $repo 'update.ps1')
. (Join-Path $repo 'update.ps1')
function Invoke-OnlineUpdate {
    param([string]$CurrentDir, [switch]$Force)
    throw 'Network boundary reached.'
}
Invoke-SafetyFixture {
    param($fixture)
    foreach ($name in 'include','lib','bin') {
        [void][IO.Directory]::CreateDirectory((Join-Path $fixture $name))
    }
    foreach ($name in 'setup_env.ps1','update.ps1') {
        [IO.File]::WriteAllText((Join-Path $fixture $name), "throw 'Unexpected script execution'")
    }
    $preview = Invoke-SdkUpdate -Root $fixture -WhatIf -Force
    if (-not ($preview -match 'No download')) { throw 'No offline preview.' }
    if (@(Get-ChildItem -LiteralPath $fixture -Force).Count -ne 5) { throw 'Preview changed fixture.' }
    # Ensure the stub actually intercepts the normal path.
    try {
        Invoke-SdkUpdate -Root $fixture
        throw 'Missing update boundary.'
    } catch {
        if ($_.Exception.Message -ne 'Network boundary reached.') { throw }
    }
    [IO.File]::WriteAllText((Join-Path $fixture '.git'), 'worktree marker')
    try {
        Invoke-SdkUpdate -Root $fixture -Force
        throw 'Checkout guard failed.'
    } catch {
        if ($_.Exception.Message -notlike 'Refusing to update a source checkout*') { throw }
    }
    Write-Output 'Passed help, argument forwarding, preview and forced checkout refusal checks.'
}
