# Each suite replaces functions in its own process. Use -Both for the CI matrix.
[CmdletBinding()]
param([switch]$Both)

$ErrorActionPreference = 'Stop'
$suites = @(Get-ChildItem -LiteralPath $PSScriptRoot -File -Filter '*.Tests.ps1' | Sort-Object Name)
if (-not $suites.Count) { throw 'No isolated tests discovered.' }

if ($Both) {
    $engines = @('powershell.exe', 'pwsh.exe')
} elseif ($PSVersionTable.PSEdition -eq 'Desktop') {
    $engines = @(Join-Path $PSHOME 'powershell.exe')
} else {
    $engines = @(Join-Path $PSHOME 'pwsh.exe')
}

foreach ($engine in $engines) {
    $name = Split-Path -Leaf $engine
    foreach ($suite in $suites) {
        Write-Output "Running $name $($suite.Name)"
        & $engine -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File $suite.FullName
        if ($LASTEXITCODE -ne 0) { throw "$name failed $($suite.Name)." }
    }
}
Write-Output "Passed $($suites.Count) suites on $($engines.Count) PowerShell engine(s)."
