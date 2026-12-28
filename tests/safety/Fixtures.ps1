# Verify each script stops after defining its functions when dot-sourced.
function Assert-SafeImport([string]$ScriptPath) {
    $statements = (Get-Command -Name $scriptPath).ScriptBlock.Ast.EndBlock.Statements
    $guard = $statements | Select-Object -Skip 1 | Where-Object {
        $_ -isnot [Management.Automation.Language.FunctionDefinitionAst]
    } | Select-Object -First 1
    if ($statements[0] -isnot [Management.Automation.Language.IfStatementAst] -or
        $statements[0].Clauses[0].Item1.Extent.Text -notmatch '^\$Help\b' -or
        $guard -isnot [Management.Automation.Language.IfStatementAst]) {
        throw 'Expected help and import guards before entry point operations.'
    }
    $condition = $guard.Clauses[0].Item1.PipelineElements[0].Expression
    if ($condition.Operator -ne 'Ieq' -or $condition.Left.Extent.Text -ne '$MyInvocation.InvocationName' -or
        $condition.Right.Value -ne '.' -or
        $guard.Clauses[0].Item2.Statements[0] -isnot [Management.Automation.Language.ReturnStatementAst]) {
        throw 'Missing import guard before entry point operations.'
    }
}

# Keep all disposable test trees outside the checkout. Use literal paths for cleanup.
function Invoke-SafetyFixture {
    param([Parameter(Mandatory)][scriptblock]$Body)

    $tempRoot = Get-Item -LiteralPath ([IO.Path]::GetTempPath()) -Force -ErrorAction Stop
    $leaf = 'sdk test ! ' + [guid]::NewGuid().ToString('N')
    $path = Join-Path $tempRoot.FullName $leaf
    [void](New-Item -ItemType Directory -Path $path -ErrorAction Stop)
    try {
        & $Body $path
    } finally {
        $dir = Get-Item -LiteralPath $path -Force -ErrorAction Stop
        if (-not $dir.PSIsContainer -or $dir.FullName -ne $path -or
            $dir.Parent.FullName.TrimEnd('\') -ne $tempRoot.FullName.TrimEnd('\') -or
            $dir.Name -cne $leaf -or
            ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unexpected fixture path. Refusing cleanup.'
        }
        Remove-Item -LiteralPath $dir.FullName -Force -Recurse -ErrorAction Stop
    }
}
