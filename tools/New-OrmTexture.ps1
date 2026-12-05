param(
    [Parameter(Mandatory)][string]$Output,
    [string]$InputDds,
    [ValidateRange(0,1)][double]$Metallic = 0,
    [ValidateRange(0,1)][double]$Roughness = 0.5,
    [ValidateRange(0,1)][double]$Occlusion = 1
)

$ErrorActionPreference = 'Stop'
$size = 8
$path = [IO.Path]::GetFullPath($Output)
$null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
$marker = [byte[]](80, 66, 82, 49)

if ($InputDds) {
    $inputPath = (Resolve-Path -LiteralPath $InputDds).ProviderPath
    if ([StringComparer]::OrdinalIgnoreCase.Equals($inputPath, $path)) {
        throw 'Choose a separate output file to keep the source DDS intact.'
    }
    if ($PSBoundParameters.ContainsKey('Occlusion') -or $PSBoundParameters.ContainsKey('Roughness') -or
        $PSBoundParameters.ContainsKey('Metallic')) {
        throw 'InputDds keeps its original RGB channels. Omit the constant material values.'
    }
    $data = [IO.File]::ReadAllBytes($inputPath)
    if ($data.Length -lt 164 -or [BitConverter]::ToUInt32($data, 0) -ne 0x20534444 -or
        [BitConverter]::ToUInt32($data, 4) -ne 124 -or [BitConverter]::ToUInt32($data, 76) -ne 32 -or
        [BitConverter]::ToUInt32($data, 84) -ne 0x30315844 -or [BitConverter]::ToUInt32($data, 128) -ne 28 -or
        [BitConverter]::ToUInt32($data, 132) -ne 3 -or [BitConverter]::ToUInt32($data, 136) -ne 0 -or
        [BitConverter]::ToUInt32($data, 140) -ne 1) {
        throw 'Expected an uncompressed DX10 DDS using single-layer R8G8B8A8_UNORM.'
    }
    $width = [BitConverter]::ToUInt32($data, 16)
    $height = [BitConverter]::ToUInt32($data, 12)
    if ($width -lt 4 -or $width -gt 16384 -or $height -lt 1 -or $height -gt 16384 -or
        (148 + 4L * $width * $height) -gt $data.Length) {
        throw 'The base mip is too narrow, invalid, or incomplete.'
    }
    for ($index = 0; $index -lt $marker.Length; $index++) {
        $data[148 + $index * 4 + 3] = $marker[$index]
    }
    [IO.File]::WriteAllBytes($path, $data)
    Get-Item -LiteralPath $path | Select-Object FullName, Length
    return
}

$channels = @($Occlusion, $Roughness, $Metallic) | ForEach-Object { [byte][Math]::Round(255 * $_) }

# DDS_HEADER + DDS_HEADER_DXT10 with one DXGI_FORMAT_R8G8B8A8_UNORM mip.
$header = [uint32[]]::new(37)
$header[0] = 0x20534444
$header[1] = 124
$header[2] = 0x100F
$header[3] = $size
$header[4] = $size
$header[5] = 4 * $size
$header[19] = 32
$header[20] = 4
$header[21] = 0x30315844
$header[27] = 0x1000
$header[32] = 28
$header[33] = 3
$header[35] = 1

$stream = [IO.File]::Open($path, [IO.FileMode]::Create, [IO.FileAccess]::Write)
$writer = [IO.BinaryWriter]::new($stream)
try {
    foreach ($value in $header) { $writer.Write($value) }
    for ($pixel = 0; $pixel -lt $size * $size; $pixel++) {
        foreach ($channel in $channels) { $writer.Write([byte]$channel) }
        if ($pixel -lt $marker.Length) { $writer.Write($marker[$pixel]) }
        else { $writer.Write([byte]255) }
    }
} finally {
    $writer.Dispose()
}
Get-Item -LiteralPath $path | Select-Object FullName, Length
