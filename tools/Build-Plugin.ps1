param(
    [Parameter(Mandatory)][string]$ShaderArchive,
    [string]$MsvcRoot,
    [string]$SdkIncludes,
    [string]$SdkLibraries,
    [string]$StagingRoot = (Join-Path $PSScriptRoot "../build/staging")
)

$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot
$staging = Join-Path $StagingRoot 'SKSE/Plugins'
$null = New-Item -ItemType Directory -Path $staging -Force
$shaderOutput = Join-Path $staging 'NativePBR'

& (Join-Path $PSScriptRoot 'Build-SkyrimShaders.ps1') -ShaderArchive $ShaderArchive -OutputDirectory $shaderOutput
$basicOutput = Join-Path $shaderOutput 'Basic'
& (Join-Path $PSScriptRoot 'Build-SkyrimShaders.ps1') -ShaderArchive $ShaderArchive -OutputDirectory $basicOutput -Basic
if (Compare-Object (Get-Content "$shaderOutput/techniques.txt") (Get-Content "$basicOutput/techniques.txt")) {
    throw 'Basic and advanced shader technique manifests differ.'
}
Copy-Item -LiteralPath (Join-Path $project 'config/WatchedNifs.txt') -Destination $shaderOutput -Force

$dll = Join-Path $staging 'NativePBR.dll'
$objectDirectory = (Join-Path $StagingRoot 'obj') + [IO.Path]::DirectorySeparatorChar
$null = New-Item -ItemType Directory -Path $objectDirectory -Force
$irradianceObject = Join-Path $objectDirectory 'DiffuseIrradiance.cso'
$irradianceSource = Join-Path $project 'shaders/DiffuseIrradiance.hlsl'
$irradianceHeader = foreach ($entry in 'Linear','DecodeSrgb') {
    & (Join-Path $PSScriptRoot 'Compile-Shader.ps1') -Source $irradianceSource -EntryPoint $entry -Output $irradianceObject -Target cs_5_0 | Out-Null
    $irradianceBytes = [IO.File]::ReadAllBytes($irradianceObject)
    'inline constexpr unsigned char diffuseIrradiance' + $entry + '[] = {' + ($irradianceBytes -join ',') + '};'
}
[IO.File]::WriteAllLines((Join-Path $objectDirectory 'DiffuseIrradianceBytecode.h'), [string[]]$irradianceHeader)
$probeSource = Join-Path $project 'shaders/DynamicProbe.hlsl'
$probeObject = Join-Path $objectDirectory 'DynamicProbe.cso'
$probeHeader = foreach ($entry in 'Capture','Summarize','Prefilter') {
    & (Join-Path $PSScriptRoot 'Compile-Shader.ps1') -Source $probeSource -EntryPoint $entry -Output $probeObject -Target cs_5_0 | Out-Null
    $bytes = [IO.File]::ReadAllBytes($probeObject)
    'inline constexpr unsigned char dynamicProbe' + $entry + '[] = {' + ($bytes -join ',') + '};'
}
[IO.File]::WriteAllLines((Join-Path $objectDirectory 'DynamicProbeBytecode.h'), [string[]]$probeHeader)
$compiler = 'cl.exe'
if ($MsvcRoot) {
    $compiler = Join-Path $MsvcRoot 'bin/Hostx64/x64/cl.exe'
}
$compilerArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/W4','/O2','/MT','/LD',"/I$objectDirectory",
    "/Fo$objectDirectory",(Join-Path $project 'src/Plugin.cpp'),(Join-Path $project 'src/MaterialBinding.cpp'),
    (Join-Path $project 'src/LightingSettings.cpp'), (Join-Path $project 'src/TextureReload.cpp'),
    (Join-Path $project 'src/NifMaterialReload.cpp'), (Join-Path $project 'src/DiffuseIrradiance.cpp'),
    (Join-Path $project 'src/DynamicProbe.cpp'))
$linkerArgs = @('/link',"/OUT:$dll","/IMPLIB:$(Join-Path $objectDirectory 'NativePBR.lib')")
if ($MsvcRoot) {
    $compilerArgs += "/I$(Join-Path $MsvcRoot 'include')"
    $linkerArgs += "/LIBPATH:$(Join-Path $MsvcRoot 'lib/x64')"
}
if ($SdkIncludes) {
    foreach ($part in @('um','shared','ucrt','winrt')) {
        $compilerArgs += "/I$(Join-Path $SdkIncludes $part)"
    }
}
if ($SdkLibraries) {
    foreach ($part in @('um/x64','ucrt/x64')) {
        $linkerArgs += "/LIBPATH:$(Join-Path $SdkLibraries $part)"
    }
}
& $compiler @compilerArgs @linkerArgs
if ($LASTEXITCODE) {
    throw "NativePBR DLL build failed with exit code $LASTEXITCODE."
}
Get-Item -LiteralPath $dll | Select-Object FullName, Length
