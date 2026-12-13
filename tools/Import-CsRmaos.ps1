[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Manifest,
    [Parameter(Mandatory)][string]$ModelRoot,
    [Parameter(Mandatory)][string]$PackRoot,
    [Parameter(Mandatory)][string]$Output,
    [string]$Inspector = (Join-Path $PSScriptRoot 'NativePBR-Inspect.exe')
)

$ErrorActionPreference = 'Stop'
function DataPath([string]$Value, [string]$Folder, [string]$Pattern) {
    $relative = $Value.Replace('\', '/').Trim() -replace '^data/', ''
    if ($relative -notmatch "^$Folder/") { $relative = "$Folder/$relative" }
    if ($relative -notmatch $Pattern -or $relative -match '[/\\]{2}|(^|/)\.{1,2}(/|$)|[:*?<>"|\x00-\x1f]' -or
        ($relative.Split('/') | Where-Object { $_ -match '[ .]$' -or $_ -match '^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\.|$)' })) {
        throw "Invalid Data-relative path: $Value"
    }
    $relative
}

function ReadNumber([string]$Value, [string]$Name, [double]$Default, [double]$Max) {
    if ([string]::IsNullOrWhiteSpace($Value)) { return $Default.ToString([cultureinfo]::InvariantCulture) }
    $number = 0.0
    if (![double]::TryParse($Value, [Globalization.NumberStyles]::Float, [cultureinfo]::InvariantCulture, [ref]$number) -or
        ![double]::IsFinite($number) -or $number -lt 0 -or $number -gt $Max) {
        throw "$Name must be a number between 0 and $Max."
    }
    $number.ToString([cultureinfo]::InvariantCulture)
}

function Confirm-RmaosHeader([string]$Path) {
    $file = [IO.File]::OpenRead($Path)
    try {
        $reader = [IO.BinaryReader]::new($file)
        $header = $reader.ReadBytes(148)
    } finally {
        $file.Dispose()
    }
    if ($header.Length -lt 128 -or [BitConverter]::ToUInt32($header, 0) -ne 0x20534444 -or
        [BitConverter]::ToUInt32($header, 4) -ne 124 -or [BitConverter]::ToUInt32($header, 76) -ne 32 -or
        [BitConverter]::ToUInt32($header, 12) -eq 0 -or [BitConverter]::ToUInt32($header, 16) -eq 0 -or
        ([BitConverter]::ToUInt32($header, 112) -band 0x2200)) {
        throw "Expected a 2D RMAOS DDS: $Path"
    }
    $fourCC = [Text.Encoding]::ASCII.GetString($header, 84, 4)
    if ($fourCC -eq 'DX10') {
        if ($header.Length -lt 148 -or [BitConverter]::ToUInt32($header, 132) -ne 3 -or
            ([BitConverter]::ToUInt32($header, 136) -band 4) -or [BitConverter]::ToUInt32($header, 140) -ne 1) {
            throw "Expected a single 2D RMAOS DDS: $Path"
        }
        $format = [BitConverter]::ToUInt32($header, 128)
        $alphaMode = [BitConverter]::ToUInt32($header, 144) -band 7
        if ($format -notin 2,10,11,28,29,71,72,74,75,77,78,87,88,91,93,98,99 -or $alphaMode -eq 2) {
            throw "Unsupported RMAOS DDS format or premultiplied channels: $Path"
        }
        return $alphaMode -ne 3 -and $format -notin 71,72,88,93
    }
    if ($fourCC -eq 'DXT1') { return $false }
    if ($fourCC -in 'DXT3','DXT5') { return $true }
    if (([BitConverter]::ToUInt32($header, 80) -band 0x40) -ne 0) {
        return ([BitConverter]::ToUInt32($header, 104) -ne 0)
    }
    throw "Unsupported RMAOS DDS format: $Path"
}

$models = @{}
$textures = @{}
$presets = @{}
$maskHeaders = @{}
foreach ($row in Import-Csv -LiteralPath $Manifest -Encoding utf8) {
    $nif = DataPath $row.Nif 'meshes' '\.nif$'
    $mask = DataPath $row.Rmaos 'textures' '_rmaos\.dds$'
    $index = 0u
    if (![uint32]::TryParse($row.Block, [ref]$index)) { throw "Invalid NIF block index in $nif." }
    if (!$models.ContainsKey($nif)) {
        $source = Join-Path $ModelRoot $nif
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing mesh $source" }
        $models[$nif] = @{}
    }
    if ($models[$nif].ContainsKey($index)) { throw "Duplicate mesh block $index in $nif." }
    $source = Join-Path $PackRoot $mask
    if (!$maskHeaders.ContainsKey($mask)) {
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing pack texture $source" }
        $maskHeaders[$mask] = Confirm-RmaosHeader $source
    }
    $alpha = if ($maskHeaders[$mask]) { -1 } else { 1 }
    $roughness = ReadNumber $row.RoughnessMultiplier 'RoughnessMultiplier' 1 4
    $defaultSpecular = if ($alpha -lt 0) { 1 } else { 0.04 }
    $specular = ReadNumber $row.SpecularMultiplier 'SpecularMultiplier' $defaultSpecular 4
    $colorSpace = switch ($row.BaseColorSpace) {
        { [string]::IsNullOrWhiteSpace($_) -or $_ -eq 'auto' } { 0; break }
        'linear' { 1; break }
        'srgb' { 2; break }
        default { throw "BaseColorSpace must be auto, linear or sRGB." }
    }
    $alphaSource = if ($alpha -lt 0) {
        'DDS alpha × SpecularMultiplier'
    } elseif ([string]::IsNullOrWhiteSpace($row.SpecularMultiplier)) {
        'default dielectric F0'
    } else {
        'authored SpecularMultiplier as constant dielectric F0'
    }
    $identity = "$($mask.ToLowerInvariant())|$roughness|$specular|$colorSpace|$alpha"
    $digest = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData(
        [Text.Encoding]::UTF8.GetBytes($identity))).Substring(0, 24).ToLowerInvariant()
    $alias = "textures/NativePBR/CS/$($digest)_rmaos.dds"
    $models[$nif][$index] = $alias
    Write-Verbose (("{0} block {1} <- {2}; R=roughness G=metallic B=AO A=dielectric F0; " +
        "alpha source={3}; specular multiplier={4}; roughness multiplier={5}; base color space={6}; output mask={7}") -f
        $nif, $index, $mask, $alphaSource, $specular, $roughness, @('auto','linear','sRGB')[$colorSpace], $alias)
    if (!$textures.ContainsKey($alias)) {
        if ($alpha -ge 0 -and [string]::IsNullOrWhiteSpace($row.SpecularMultiplier)) {
            Write-Warning "No continuous alpha in $mask. Using dielectric F0 0.04. Supply the authored SpecularMultiplier to match CS."
        }
        $textures[$alias] = $source
        $presets[$alias] = @("Mask=$alias", 'RmaosMode=1', "RoughnessMultiplier=$roughness",
            "RmaosSpecularMultiplier=$specular", "RmaosAlphaOverride=$alpha", "BaseColorSpace=$colorSpace")
    }
}
if (!$models.Count) { throw 'The manifest must contain Nif, Block, Rmaos rows.' }

$Inspector = (Resolve-Path -LiteralPath $Inspector).ProviderPath
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if (Test-Path -LiteralPath $destination) { throw "Output already exists: $destination" }
$parent = Split-Path -Parent $destination
$stage = Join-Path $parent ('.NativePBR-migration-' + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $stage
try {
    foreach ($entry in $models.GetEnumerator()) {
        $target = Join-Path $stage $entry.Key
        $null = New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force
        $edits = foreach ($index in ($entry.Value.Keys | Sort-Object)) {
            [string]$index
            $entry.Value[$index].Replace('/', '\')
        }
        & $Inspector --patch-mask (Join-Path $ModelRoot $entry.Key) $target @edits
        if ($LASTEXITCODE) { throw "Mesh patch failed: $($entry.Key)" }
    }
    foreach ($entry in $textures.GetEnumerator()) {
        $target = Join-Path $stage $entry.Key
        $null = New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force
        Copy-Item -LiteralPath $entry.Value -Destination $target
    }
    $settingsDirectory = Join-Path $stage 'SKSE/Plugins/NativePBR/Materials'
    $null = New-Item -ItemType Directory -Path $settingsDirectory -Force
    $manifestId = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData(
        [Text.Encoding]::UTF8.GetBytes(($presets.Keys | Sort-Object) -join "`n"))).Substring(0, 24).ToLowerInvariant()
    $settingsFile = Join-Path $settingsDirectory ("CS-" + $manifestId + '.ini')
    $section = 0
    $settings = foreach ($key in ($presets.Keys | Sort-Object)) {
        ++$section
        "[Material.$section]"
        $presets[$key]
        ''
    }
    [IO.File]::WriteAllLines($settingsFile, [string[]]$settings, [Text.UTF8Encoding]::new($false))
    [IO.Directory]::Move($stage, $destination)
    Get-Item -LiteralPath $destination
} catch {
    throw "Migration stopped. Partial files are available at $stage. $_"
}

