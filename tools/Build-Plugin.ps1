param(
    [string]$ShaderArchive,
    [string]$ReferenceShaderDirectory,
    [string]$MsvcRoot,
    [string]$SdkIncludes,
    [string]$SdkLibraries,
    [switch]$ReuseStagedShaders,
    [string]$StagingRoot = (Join-Path $PSScriptRoot "../build/staging")
)

$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot
$staging = Join-Path $StagingRoot 'SKSE/Plugins'
$null = New-Item -ItemType Directory -Path $staging -Force
$shaderOutput = Join-Path $staging 'NativePBR'

$basicOutput = Join-Path $shaderOutput 'Basic'
$dryOutput = Join-Path $shaderOutput 'Dry'
if (!$ReuseStagedShaders) {
    $shaderBuild = Join-Path $PSScriptRoot 'Build-SkyrimShaders.ps1'
    if ($ShaderArchive) {
        & $shaderBuild -ShaderArchive $ShaderArchive -OutputDirectory $shaderOutput
        & $shaderBuild -ShaderArchive $ShaderArchive -OutputDirectory $basicOutput -Basic
        & $shaderBuild -ShaderArchive $ShaderArchive -OutputDirectory $dryOutput -Dry
    } elseif ($ReferenceShaderDirectory) {
        & $shaderBuild -ReferenceShaderDirectory $ReferenceShaderDirectory -OutputDirectory $shaderOutput
        & $shaderBuild -ReferenceShaderDirectory (Join-Path $ReferenceShaderDirectory 'Basic') -OutputDirectory $basicOutput -Basic
        & $shaderBuild -ReferenceShaderDirectory (Join-Path $ReferenceShaderDirectory 'Dry') -OutputDirectory $dryOutput -Dry
    } else {
        throw 'Supply ShaderArchive or ReferenceShaderDirectory, or reuse staged shaders.'
    }
} else {
    foreach ($dir in $shaderOutput,$basicOutput,$dryOutput) {
        if (@(Get-ChildItem -LiteralPath $dir -File -Filter '*.cso').Count -ne 96) {
            throw "Expected 96 staged shaders: $dir"
        }
    }
}
foreach ($variant in $basicOutput, $dryOutput) {
    if (Compare-Object (Get-Content "$shaderOutput/techniques.txt") (Get-Content "$variant/techniques.txt")) {
        throw "Shader technique manifest differs for $variant."
    }
}
Copy-Item -LiteralPath (Join-Path $project 'config/WatchedNifs.txt') -Destination $shaderOutput -Force
Copy-Item -LiteralPath (Join-Path $project 'config/NativePBR.example.ini') -Destination $shaderOutput -Force

$dll = Join-Path $staging 'NativePBR.dll'
$objectDirectory = (Join-Path $StagingRoot 'obj') + [IO.Path]::DirectorySeparatorChar
$null = New-Item -ItemType Directory -Path $objectDirectory -Force
$packIds = foreach ($row in Get-Content -LiteralPath "$shaderOutput/techniques.txt") {
    if ($row -cnotmatch '^([0-9a-f]{8}) ([0-9a-f]{32})$') { throw "Invalid packaged technique: $row" }
    $technique = $Matches[1]
    $original = $Matches[2]
    $variants = foreach ($directory in $shaderOutput, $basicOutput, $dryOutput) {
        $shaderPath = Join-Path $directory "$original.cso"
        $shader = [IO.File]::ReadAllBytes($shaderPath)
        if ($shader.Length -lt 32 -or [Text.Encoding]::ASCII.GetString($shader, 0, 4) -ne 'DXBC' -or
            [BitConverter]::ToUInt32($shader, 24) -ne $shader.Length) { throw "Invalid DXBC: $shaderPath" }
        '{' + ($shader[4..19] -join ',') + '}'
    }
    [pscustomobject]@{
        Original = $original
        Entry = '    {{' + ([Convert]::FromHexString($original) -join ',') + '},0x' + $technique + 'u,' +
            ($variants -join ',') + '},'
    }
}
if (@($packIds).Count -ne 96 -or @($packIds.Original | Sort-Object -Unique).Count -ne 96) {
    throw 'Expected 96 unique packaged shader IDs.'
}
$packHeader = @('constexpr PackShaderIds shaderPack[] = {') + @($packIds | Sort-Object Original | Select-Object -ExpandProperty Entry) + @('};')
[IO.File]::WriteAllLines((Join-Path $objectDirectory 'ShaderPackData.h'), $packHeader)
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
$probeHeader = foreach ($entry in 'Capture','Summarize','Prefilter','EnbGgx') {
    & (Join-Path $PSScriptRoot 'Compile-Shader.ps1') -Source $probeSource -EntryPoint $entry -Output $probeObject -Target cs_5_0 | Out-Null
    $bytes = [IO.File]::ReadAllBytes($probeObject)
    'inline constexpr unsigned char dynamicProbe' + $entry + '[] = {' + ($bytes -join ',') + '};'
}
[IO.File]::WriteAllLines((Join-Path $objectDirectory 'DynamicProbeBytecode.h'), [string[]]$probeHeader)
$ssrObject=Join-Path $objectDirectory 'History99.cso'
& (Join-Path $PSScriptRoot 'Compile-Shader.ps1') -Source (Join-Path $project 'shaders/History99.hlsl') -EntryPoint main -Output $ssrObject -Target cs_5_0 | Out-Null
[IO.File]::WriteAllText((Join-Path $objectDirectory 'History99.h'), 'inline constexpr unsigned char snapshot99[] = {' + ([IO.File]::ReadAllBytes($ssrObject) -join ',') + '};')
$compiler = 'cl.exe'
if ($MsvcRoot) {
    $compiler = Join-Path $MsvcRoot 'bin/Hostx64/x64/cl.exe'
}
$compilerArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/W4','/O2','/MT','/LD',"/I$objectDirectory",
    "/Fo$objectDirectory",(Join-Path $project 'src/Plugin.cpp'),(Join-Path $project 'src/MaterialBinding.cpp'),
    (Join-Path $project 'src/LightingSettings.cpp'), (Join-Path $project 'src/TextureReload.cpp'),
    (Join-Path $project 'src/NifMaterialReload.cpp'), (Join-Path $project 'src/DiffuseIrradiance.cpp'),
    (Join-Path $project 'src/DynamicProbe.cpp'),
    (Join-Path $project 'vendor/MinHook/src/buffer.c'),
    (Join-Path $project 'vendor/MinHook/src/hook.c'),
    (Join-Path $project 'vendor/MinHook/src/trampoline.c'),
    (Join-Path $project 'vendor/MinHook/src/hde/hde64.c'))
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

$toolsOutput = Join-Path $StagingRoot 'Tools'
$null = New-Item -ItemType Directory -Path $toolsOutput -Force
$inspector = Join-Path $toolsOutput 'NativePBR-Inspect.exe'
$inspectorArgs = @('/nologo','/std:c++20','/utf-8','/EHsc','/W4','/O2','/MT',
    "/Fo$(Join-Path $objectDirectory 'Inspect-NifMaterials.obj')",
    (Join-Path $project 'tools/Inspect-NifMaterials.cpp'))
$inspectorArgs += @($compilerArgs | Where-Object { $_.StartsWith('/I') })
$inspectorLink = @("/OUT:$inspector") + @($linkerArgs | Where-Object { $_.StartsWith('/LIBPATH:') })
& $compiler @inspectorArgs (Join-Path $objectDirectory 'NifMaterialReload.obj') /link @inspectorLink
if ($LASTEXITCODE) {
    throw "NativePBR inspector build failed with exit code $LASTEXITCODE."
}
foreach ($tool in 'Inspect-Mo2Materials.ps1', 'Inspect-AssetSources.mjs', 'Import-CsRmaos.ps1', 'Build-NormalMips.py', 'Build-MetalCoverageMips.py', 'Bake-SkyVisibility.py', 'prefilter_environment.py', 'Bake-BrdfLut.py', 'Build-MaterialMips.py', 'Pack-MaterialMask.py', 'Test-MaterialMix51.py', 'MaterialMix51.zh-CN.md', 'MaterialMips.zh-CN.md', 'Parameters.zh-CN.md', 'Performance52.zh-CN.md', 'Performance53.zh-CN.md', 'Runtime54.zh-CN.md') {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $tool) -Destination $toolsOutput -Force
}

