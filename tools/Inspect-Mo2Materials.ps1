param(
    [Parameter(Mandatory)][string]$Instance,
    [Parameter(Mandatory)][string]$Profile,
    [Parameter(Mandatory)][string[]]$Nif,
    [string]$GameData,
    [string]$Inspector = (Join-Path $PSScriptRoot 'NativePBR-Inspect.exe'),
    [string[]]$Plugin,
    [string[]]$Archive,
    [string[]]$Asset,
    [switch]$MaterialReport
)

$ErrorActionPreference = 'Stop'
$Instance = (Resolve-Path -LiteralPath $Instance).ProviderPath
if (!$GameData) { $GameData = Join-Path $Instance 'StockGame/Data' }
$modList = Join-Path $Instance "profiles/$Profile/modlist.txt"
$mods = Join-Path $Instance 'mods'
$roots = @(
    Join-Path $Instance 'overwrite'
    foreach ($line in Get-Content -LiteralPath $modList -Encoding utf8) {
        if ($line.StartsWith('+')) { Join-Path $mods $line.Substring(1) }
    }
    $GameData
) | Where-Object { Test-Path -LiteralPath $_ -PathType Container } |
    ForEach-Object { (Resolve-Path -LiteralPath $_).ProviderPath }
if (!$roots) { throw 'No readable loose asset roots in the supplied portable instance.' }
$roots = @($roots)
$Inspector = (Resolve-Path -LiteralPath $Inspector).ProviderPath
$list = [IO.Path]::GetTempFileName()
try {
    [IO.File]::WriteAllLines($list, [string[]]@($roots | Select-Object -Skip 1))
    [string[]]$inspectOptions = @()
    if ($MaterialReport) { $inspectOptions += '--material-report' }
    & $Inspector $roots[0] --roots $list @inspectOptions @Nif
    if ($LASTEXITCODE) {
        if (!$Archive) { throw "NativePBR inspector failed ($LASTEXITCODE)." }
        Write-Warning 'Some NIFs could not be read from loose files. The archive report checks their source paths.'
    }
} finally {
    Remove-Item -LiteralPath $list
}

if ($Plugin -or $Archive -or $Asset) {
    function ProfileFile([string]$Value) {
        if ([IO.Path]::IsPathRooted($Value)) { return (Resolve-Path -LiteralPath $Value).ProviderPath }
        if ($Value -ne [IO.Path]::GetFileName($Value)) { throw "Supply a file name or absolute path: $Value" }
        foreach ($root in $roots) {
            $candidate = Join-Path $root $Value
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
        throw "The profile roots do not contain $Value."
    }
    $arguments = @(
        foreach ($value in $Nif) {
            if (![IO.Path]::IsPathRooted($value)) { '--model'; $value }
        }
        foreach ($value in $Asset) { '--asset'; $value }
        foreach ($value in $Plugin) { '--plugin'; ProfileFile $value }
        foreach ($value in $Archive) { '--archive'; ProfileFile $value }
    )
    $rootList = [IO.Path]::GetTempFileName()
    try {
        [IO.File]::WriteAllLines($rootList, [string[]]$roots)
        $report = & node (Join-Path $PSScriptRoot 'Inspect-AssetSources.mjs') --roots-file $rootList @arguments
        if ($LASTEXITCODE) { throw "NativePBR source inspection failed ($LASTEXITCODE)." }
        $report
    } finally {
        Remove-Item -LiteralPath $rootList
    }
}

