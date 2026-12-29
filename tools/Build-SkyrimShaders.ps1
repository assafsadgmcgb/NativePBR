param(
    [Parameter(Mandatory, ParameterSetName='Archive')][string]$ShaderArchive,
    [Parameter(Mandatory, ParameterSetName='Reference')][string]$ReferenceShaderDirectory,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '../build/staging/SKSE/Plugins/NativePBR'),
    [Parameter(ParameterSetName='Archive')][switch]$VerifyStaged,
    [switch]$Basic,
    [switch]$Dry
)

$ErrorActionPreference = 'Stop'
$OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$project = Split-Path $PSScriptRoot
$sourceRoot = Join-Path $project 'vendor/aers/Lighting'
$variantWork = if ($Basic) { 'build/skyrim-basic' } elseif ($Dry) { 'build/skyrim-dry' } else { 'build/skyrim' }
$buildDirectory = Join-Path $project $variantWork
$null = New-Item -ItemType Directory -Path $buildDirectory -Force

function Replace-Unique([string]$Source, [string]$Before, [string]$After) {
    $match = $Source.IndexOf($Before, [StringComparison]::Ordinal)
    if ($match -lt 0 -or $Source.IndexOf($Before, $match + $Before.Length, [StringComparison]::Ordinal) -ge 0) {
        throw "Expected one shader patch point: $Before"
    }
    $Source.Replace($Before, $After)
}

$geometry = [IO.File]::ReadAllText((Join-Path $sourceRoot 'include/ConstantBuffers.h'))
$geometry = Replace-Unique $geometry '    float2 NumLightNumShadowLight' @'
    float4 ExpandedPosition[25] : packoffset(c30);
    float4 ExpandedColor[25] : packoffset(c55);
    float4 ExpandedCount : packoffset(c80);
    float2 NumLightNumShadowLight
'@
[IO.File]::WriteAllText((Join-Path $buildDirectory 'Geometry93.h'), $geometry)
$source = [IO.File]::ReadAllText((Join-Path $sourceRoot 'BSLightingShader.ps.hlsl'))
$source = Replace-Unique $source 'PS_OUTPUT PSMain(PS_INPUT input)' @'
#include "../../shaders/SkyrimPbr.hlsli"

PS_OUTPUT PSMain(PS_INPUT input)
'@
$motion = [regex]::Match($source, '(?s)    // motion vector\r?\n.*?(?=#if defined\(AMBIENT_SPECULAR\))')
if (!$motion.Success) { throw 'Missing motion vector block.' }
$source = Replace-Unique $source $motion.Value ''
$alphaTest = @'
#if defined(DO_ALPHA_TEST)
    if (v_OutAlpha - AlphaTestRefCB.x < 0)
    {
        discard;
    }
#endif
'@
$lateAlpha = [regex]::Match($source, '(?m)^#if defined\(DO_ALPHA_TEST\)\r?\n    if \(v_OutAlpha - AlphaTestRefCB.x < 0\)\r?\n    \{\r?\n        discard;\r?\n    \}\r?\n#endif')
if (!$lateAlpha.Success) { throw 'Missing alpha-test block.' }
$source = Replace-Unique $source $lateAlpha.Value ''
$source = Replace-Unique $source '    int v_TotalLightCount = min(7, NumLightNumShadowLight.x);' @'
#if defined(DO_ALPHA_TEST)
#if defined(ADDITIONAL_ALPHA_MASK)
    const float v_OutAlpha = input.VertexColor.w * v_Diffuse.w;
#else
    const float v_OutAlpha = input.VertexColor.w * MaterialData.z * v_Diffuse.w;
#endif
#endif
    bool expanded93 = false;
    [branch] if (namedLayout != 0 && (pbrState.y & 2304u) == 2048u) {
        float2 n = ExpandedCount.xy;
        expanded93 = all(isfinite(n)) && n.x >= 1 && n.x <= 25 &&
            n.y >= 0 && n.y <= min(n.x,4.0) && all(n == floor(n)) &&
            asuint(ExpandedCount.z) == (uint)n.x;
    }
    int v_TotalLightCount = expanded93 ? (int)ExpandedCount.x : min(7, NumLightNumShadowLight.x);
'@
$source = Replace-Unique $source '    int v_ShadowLightCount = min(4, NumLightNumShadowLight.y);' '    int v_ShadowLightCount = expanded93 ? (int)ExpandedCount.y : min(4, NumLightNumShadowLight.y);'

$source = Replace-Unique $source '    float v_OutAlpha = input.VertexColor.w * MaterialData.z * v_Diffuse.w;' @'
#if !defined(DO_ALPHA_TEST)
    float v_OutAlpha = input.VertexColor.w * MaterialData.z * v_Diffuse.w;
#endif
'@
$source = Replace-Unique $source '    float v_OutAlpha = input.VertexColor.w * v_Diffuse.w;' @'
#if !defined(DO_ALPHA_TEST)
    float v_OutAlpha = input.VertexColor.w * v_Diffuse.w;
#endif
'@
$source = Replace-Unique $source '    PS_OUTPUT output;' @'
    PS_OUTPUT output;
    const uint4 pbrState = NativePbrMaterialState.Load(0);
    const bool hasPbrState = pbrState.x == 0x4E504252;
    const uint pbrFlags = hasPbrState ? pbrState.z : 0;
    const uint namedLayout = hasPbrState ? (pbrState.y & 255u) : 0;
    const float pbrMipBias = namedLayout && (pbrState.y & 1024u) ? 0.875 : 0.0;
'@
$source = Replace-Unique $source '    float2 v_TexCoords = input.TexCoords.xy;' @'
    float2 v_TexCoords = input.TexCoords.xy;
#if !defined(NATIVEPBR_BASIC) && defined(HAS_VIEW_DIRECTION_VECTOR_OUTPUT)
    [branch] if ((pbrFlags & HeightMask) != 0) {
#if defined(DRAW_IN_WORLDSPACE)
        const float3x3 tangentBasis = float3x3(input.TangentWorldTransform0.xyz, input.TangentWorldTransform1.xyz, input.TangentWorldTransform2.xyz);
#else
        const float3x3 tangentBasis = float3x3(input.TangentModelTransform0.xyz, input.TangentModelTransform1.xyz, input.TangentModelTransform2.xyz);
#endif
        v_TexCoords = PbrHeightUV(v_TexCoords, mul(v_ViewDirectionVec, tangentBasis));
    }
#endif
'@
$source = Replace-Unique $source '    float3 v_DiffuseAccumulator = 0;' @'
    __NATIVE_PBR_ALPHA_TEST__
    float ssrCoverage99 = 1.0;
    bool usePbr = true;
    [branch] if (namedLayout == 0) {
        usePbr = IsNativePbrMask(pbrFlags);
    }
    const float4 maskChannels = SampleEnvironmentMask(v_TexCoords.xy, namedLayout, pbrFlags, pbrMipBias);
    const float3 orm = namedLayout == 2 ? maskChannels.bgr : namedLayout == 3 ? maskChannels.brg : maskChannels.rgb;
    const float specularMask = namedLayout == 3 ? maskChannels.a : 1.0;
    const float3 reflection = reflect(-v_ViewDirectionVec, v_CommonSpaceNormal.xyz);
    float3 v_OutDiffuse;
    // The marker is uniform per draw: it reads fixed texels of the bound texture.
    [branch] if (usePbr) {
#if defined(DRAW_IN_WORLDSPACE)
        const float3x3 pbrBasis = float3x3(input.TangentWorldTransform0.xyz, input.TangentWorldTransform1.xyz, input.TangentWorldTransform2.xyz);
#else
        const float3x3 pbrBasis = float3x3(input.TangentModelTransform0.xyz, input.TangentModelTransform1.xyz, input.TangentModelTransform2.xyz);
#endif
        const float3 meshNormal = float3(pbrBasis[0].z, pbrBasis[1].z, pbrBasis[2].z);
        const float3 normalDx = ddx_fine(v_CommonSpaceNormal.xyz);
        const float3 normalDy = ddy_fine(v_CommonSpaceNormal.xyz);
#if defined(DEFSHADOW) || defined(SHADOW_DIR)
        const float4 pbrShadows = v_ShadowMask;
        const int pbrShadowCount = v_ShadowLightCount;
#else
        const float4 pbrShadows = 1;
        const int pbrShadowCount = 0;
#endif
        float3 baseColor = v_Diffuse.rgb;
        [branch] if (namedLayout != 0 && (pbrFlags & DecodeBaseSrgb) != 0) {
            baseColor = PbrDecodeSrgb(baseColor);
        }
        v_OutDiffuse = ShadeSkyrimPbr(baseColor, input.VertexColor.rgb, orm, v_CommonSpaceNormal.xyz, v_ViewDirectionVec,
            v_CommonSpaceVertexPos, input.ProjVertexPos.xy, v_MotionVector, reflection, meshNormal,
            normalDx, normalDy, v_TexCoords.xy, dot(v_Normal.xyz, v_Normal.xyz), pbrShadows, v_TotalLightCount, pbrShadowCount, pbrBasis, specularMask, pbrState, pbrFlags, expanded93, ssrCoverage99, input.ProjVertexPos.z, dot(PreviousViewProjMatrixUnjittered[3], input.PreviousWorldVertexPos));
    } else {
    float3 v_DiffuseAccumulator = 0;
'@
$source = Replace-Unique $source '    __NATIVE_PBR_ALPHA_TEST__' $alphaTest
$source = Replace-Unique $source '            int v_ShadowMaskOffset = (int) dot(ShadowLightMaskSelect.xyzw, M_IdentityMatrix[currentLight].xyzw);' '            int v_ShadowMaskOffset = clamp((int)ShadowLightMaskSelect[currentLight], 0, 3);'
$source = Replace-Unique $source '            v_ShadowedFactor = dot(v_ShadowMask.xyzw, M_IdentityMatrix[v_ShadowMaskOffset].xyzw);' '            v_ShadowedFactor = v_ShadowMask[v_ShadowMaskOffset];'
$source = Replace-Unique $source '    float v_EnvMapMask = TexEnvMaskSampler.Sample(EnvMaskSampler, v_TexCoords.xy).x;' '    float v_EnvMapMask = orm.r;'
$source = $source.Replace('TexDiffuseSampler.Sample(DiffuseSampler, v_TexCoords.xy)', 'SampleLiveDiffuse(v_TexCoords.xy, pbrFlags)')
$source = $source.Replace('TexNormalSampler.Sample(NormalSampler, v_TexCoords.xy)', 'SampleLiveNormal(v_TexCoords.xy, pbrFlags, pbrMipBias)')
$source = Replace-Unique $source '    float4 v_Diffuse = SampleLiveDiffuse(v_TexCoords.xy, pbrFlags).xyzw;' @'
    float4 v_Diffuse = SampleLiveDiffuse(v_TexCoords.xy, pbrFlags).xyzw;
#if !defined(NATIVEPBR_BASIC)
    // Coverage follows the mesh UV for both alpha blending and cutouts.
    [branch] if (PbrAdvancedFeatures && (pbrFlags & HeightMask) != 0)
        v_Diffuse.a = SampleLiveDiffuse(input.TexCoords.xy, pbrFlags).a;
#endif
'@
$source = Replace-Unique $source '    float v_EnvMapScale = EnvmapData.x;' '    float v_EnvMapScale = LiveEnvironmentScale(pbrState, pbrFlags);'
$source = Replace-Unique $source '    float v_HasEnvMapMask = EnvmapData.y;' '    float v_HasEnvMapMask = LiveEnvironmentMaskPresent(pbrFlags);'
$source = Replace-Unique $source '    float3 v_ReflectionVec = 2 * dot(v_CommonSpaceNormal.xyz, v_ViewDirectionVec.xyz) * v_CommonSpaceNormal.xyz - v_ViewDirectionVec.xyz;' ''
$source = Replace-Unique $source '    float3 v_EnvMapColor = TexEnvSampler.Sample(EnvSampler, v_ReflectionVec.xyz).xyz * v_EnvMapIntensity;' '    float3 v_EnvMapColor = SampleLiveEnvironment(reflection, pbrFlags) * v_EnvMapIntensity;'
$ssrLine = '    output.Normal.w = SSRParams.w * smoothstep(v_SpecMaskBegin, v_SpecMaskSpan, v_SpecularPower);'
$source = Replace-Unique $source $ssrLine ($ssrLine + [Environment]::NewLine + '    output.Normal.w *= ssrCoverage99;')
$source = Replace-Unique $source '    float3 v_OutDiffuse = v_DiffuseAccumulator.xyz * v_Diffuse.xyz * v_VertexColor.xyz;' '    v_OutDiffuse = v_DiffuseAccumulator.xyz * v_Diffuse.xyz * v_VertexColor.xyz;'
$source = Replace-Unique $source '    float ssrCoverage99 = 1.0;
    bool usePbr = true;' ($motion.Value + '    float ssrCoverage99 = 1.0;
    bool usePbr = true;')
$source = Replace-Unique $source '    float FirstPerson = ' ("    }" + [Environment]::NewLine + '    float FirstPerson = ')
$source = Replace-Unique $source 'input.FogParam.xyz, v_FogAmount)' 'input.FogParam.xyz, input.FogParam.w)'
[IO.File]::WriteAllText((Join-Path $buildDirectory 'Lighting-pbr.ps.hlsl'), $source)

function Read-Signature([byte[]]$Container, [string]$SignatureName) {
    $count = [BitConverter]::ToUInt32($Container, 28)
    for ($chunk = 0; $chunk -lt $count; $chunk++) {
        $part = [BitConverter]::ToInt32($Container, 32 + $chunk * 4)
        if ([Text.Encoding]::ASCII.GetString($Container, $part, 4) -ne $SignatureName) {
            continue
        }
        $start = $part + 8
        $entryCount = [BitConverter]::ToInt32($Container, $start)
        $entryOffset = [BitConverter]::ToInt32($Container, $start + 4)
        return @(for ($idx = 0; $idx -lt $entryCount; $idx++) {
            $position = $start + $entryOffset + $idx * 24
            $nameOffset = $start + [BitConverter]::ToInt32($Container, $position)
            $end = [Array]::IndexOf($Container, [byte]0, $nameOffset)
            $name = [Text.Encoding]::ASCII.GetString($Container, $nameOffset, $end - $nameOffset).ToLowerInvariant()
            # Exclude used-mask, which may change when computing different lighting.
            '{0}:{1}:{2}' -f $name, [Convert]::ToHexString($Container[($position + 4)..($position + 19)]), $Container[$position + 20]
        })
    }
    throw "Missing DXBC signature $SignatureName"
}

$flags = [ordered]@{
    VC = 0x1
    SKINNED = 0x2
    SPECULAR = 0x200
    SHADOW_DIR = 0x2000
    DEFSHADOW = 0x4000
    AMBIENT_SPECULAR = 0x20000
    DO_ALPHA_TEST = 0x100000
    CHARACTER_LIGHT = 0x400000
    ADDITIONAL_ALPHA_MASK = 0x800000
}
$supportedFlags = 0
foreach ($flag in $flags.Values) { $supportedFlags = $supportedFlags -bor $flag }
$techniques = @{}
if ($ReferenceShaderDirectory) {
    foreach ($line in Get-Content -LiteralPath (Join-Path $ReferenceShaderDirectory 'techniques.txt')) {
        if ($line -cnotmatch '^([0-9a-f]{8}) ([0-9a-f]{32})$') { throw "Invalid reference mapping: $line" }
        $technique = [Convert]::ToInt32($Matches[1], 16)
        if (($technique -band (-bnot $supportedFlags)) -ne 0x01000000 -or $techniques.ContainsKey($technique)) {
            throw "Unexpected reference technique: $line"
        }
        $techniques[$technique] = $Matches[2]
    }
    if ($techniques.Count -ne 96) { throw 'Expected the 96 mappings from a validated Lighting shader pack.' }
} else {
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $ShaderArchive).ProviderPath)
    if ($bytes.Length -lt 128 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 3) -ne 'BSA') {
        throw 'Expected an original Skyrim SE Shaders.bsa archive.'
    }
    $encoding = [Text.Encoding]::Latin1
    $byteText = $encoding.GetString($bytes)
    $tag = [regex]::Escape($encoding.GetString([BitConverter]::GetBytes([uint32]0x11223344)))
    foreach ($record in [regex]::Matches($byteText, $tag + '(?s:(?=.{76}DXBC))')) {
        $header = $record.Index
        $technique = [BitConverter]::ToInt32($bytes, $header + 8)
        if (($technique -band (-bnot $supportedFlags)) -ne 0x01000000 -or $header + 108 -gt $bytes.Length -or
            [BitConverter]::ToUInt32($bytes, $header + 4) -ne [BitConverter]::ToUInt32($bytes, $header + 104)) {
            continue
        }
        if ($techniques.ContainsKey($technique)) { $techniques[$technique] = $null }
        else { $techniques[$technique] = $header + 80 }
    }
}
$validated = [Collections.Generic.List[IO.FileInfo]]::new()
$techniqueManifest = [Collections.Generic.List[string]]::new()
$compilerScript = Join-Path $PSScriptRoot 'Compile-Shader.ps1'
& $compilerScript -LoadCompilerOnly
$jobs = [Collections.Generic.List[object]]::new()
foreach ($technique in ($techniques.Keys | Sort-Object)) {
    if ($ReferenceShaderDirectory) {
        $shaderId = $techniques[$technique]
        $original = [IO.File]::ReadAllBytes((Join-Path $ReferenceShaderDirectory "$shaderId.cso"))
    } else {
        $offset = $techniques[$technique]
        if ($null -eq $offset) { continue }
        $length = [BitConverter]::ToInt32($bytes, $offset + 24)
        if ($length -lt 32 -or $length -gt $bytes.Length - $offset) {
            throw 'Invalid DXBC length in shader archive.'
        }
        $original = [byte[]]::new($length)
        [Array]::Copy($bytes, $offset, $original, 0, $length)
        $shaderId = [Convert]::ToHexString($original[4..19]).ToLowerInvariant()
    }
    # Other passes in the archive reuse these IDs. The Lighting pass writes
    # scene color, motion vectors and normals, so single-target passes are not candidates.
    if (@(Read-Signature $original 'OSGN').Count -ne 3) {
        Write-Verbose ('Excluded {0:x8} ({1}): not a three-target Lighting pass.' -f $technique, $shaderId)
        continue
    }
    if ($VerifyStaged) {
        $temporary = Join-Path $OutputDirectory "$shaderId.cso"
        if (!(Test-Path -LiteralPath $temporary -PathType Leaf)) { continue }
    } else {
        $file = Join-Path $buildDirectory ('{0:x8}.hlsl' -f $technique)
        $wrapper = @('#define PIXELSHADER', '#define ENVMAP')
        if ($Basic) { $wrapper += '#define NATIVEPBR_BASIC' }
        if ($Dry) { $wrapper += '#define NATIVEPBR_DRY' }
        foreach ($flag in $flags.Keys) {
            if ($technique -band $flags[$flag]) {
                $wrapper += "#define $flag"
            }
        }
        $wrapper += @(
            '#include "../../shaders/NativePBR.hlsli"',
            '#include "../../vendor/aers/Lighting/include/Defines.h"',
            '#include "../../vendor/aers/Lighting/include/InputOutput.h"',
            '#include "Geometry93.h"',
            '#include "Lighting-pbr.ps.hlsl"'
        )
        [IO.File]::WriteAllLines($file, $wrapper)
        $temporary = Join-Path $buildDirectory "$shaderId.cso"
    }
    $jobs.Add([pscustomobject]@{ Shader=$shaderId; Technique=$technique; Path=$temporary; InputFile=$file; Original=$original })
}
if (!$VerifyStaged) {
    # Build independent files together. No DLL or installed shader is changed on a partial build.
    $results = @($jobs | ForEach-Object -Parallel {
        try {
            [NativePbr.ShaderCompiler]::Compile($_.InputFile,'PSMain',$_.Path,'ps_5_0')
            'ok'
        } catch { $_.Exception.Message }
    } -ThrottleLimit 6)
    if ($results.Count -ne $jobs.Count -or @($results | Where-Object { $_ -ne 'ok' }).Count) {
        throw ($results | Where-Object { $_ -ne 'ok' } | Select-Object -First 2 | Out-String)
    }
}
foreach ($job in $jobs) {
    $original=$job.Original
    $temporary=$job.Path
    $technique=$job.Technique
    $shaderId=$job.Shader
    $compiled = [IO.File]::ReadAllBytes($temporary)
    $compatible = $true
    foreach ($signature in @('ISGN', 'OSGN')) {
        $before = @(Read-Signature $original $signature)
        $after = @(Read-Signature $compiled $signature)
        if (Compare-Object $before $after) {
            Write-Warning ('Skipped {0:x8} because {1} differs from the original.' -f $technique, $signature)
            $compatible = $false
        }
    }
    $bindingPattern = '(?m)^dcl_(?:constantbuffer\b|resource_|sampler\b)[^\r\n]*'
    $originalBindings = @([regex]::Matches([NativePbr.ShaderCompiler]::Disassemble($original), $bindingPattern).Value)
    $compiledBindings = @([regex]::Matches([NativePbr.ShaderCompiler]::Disassemble($compiled), $bindingPattern).Value)
    $nativePbrBindings = @(
        'dcl_resource_texturecube (float,float,float,float) t107'
        'dcl_resource_texturecube (float,float,float,float) t108'
        'dcl_resource_texturecube (float,float,float,float) t109'
        'dcl_resource_texturecube (float,float,float,float) t110'
        'dcl_resource_texturecube (float,float,float,float) t111'
        'dcl_resource_texturecube (float,float,float,float) t112'
        'dcl_resource_texture2d (float,float,float,float) t114'
        'dcl_resource_buffer (uint,uint,uint,uint) t122'
        'dcl_resource_texture2d (float,float,float,float) t123'
        'dcl_resource_texture2d (float,float,float,float) t124'
        'dcl_resource_texturecube (float,float,float,float) t125'
        'dcl_resource_texture2d (float,float,float,float) t126'
        'dcl_resource_texture2d (float,float,float,float) t127'
        'dcl_resource_texturecube (float,float,float,float) t121'
        'dcl_resource_texturecube (float,float,float,float) t120'
    )
    if (!$Basic) {
        $nativePbrBindings += @(
            'dcl_resource_texture2d (float,float,float,float) t113'
            'dcl_resource_texture2d (float,float,float,float) t115'
            'dcl_resource_texture2d (float,float,float,float) t116'
            'dcl_resource_texture2d (float,float,float,float) t117'
            'dcl_resource_texture2d (float,float,float,float) t118'
            'dcl_resource_buffer (float,float,float,float) t119'
        )
    }
    $expectedBindings = if ($ReferenceShaderDirectory) { $originalBindings } else { $originalBindings + $nativePbrBindings }
    $expectedBindings = @($expectedBindings | ForEach-Object {
        if ($_ -ceq 'dcl_constantbuffer CB2[30], dynamicIndexed') { 'dcl_constantbuffer CB2[81], dynamicIndexed' } else { $_ }
    })
    $lampBindings = @('dcl_constantbuffer CB13[348], dynamicIndexed',
        'dcl_resource_texture2d (float,float,float,float) t33',
        'dcl_resource_buffer (float,float,float,float) t34',
        'dcl_resource_texture2darray (float,float,float,float) t35')
    $expectedBindings = @($expectedBindings + $lampBindings | Select-Object -Unique)
    $expectedBindings = @($expectedBindings + 'dcl_resource_texture2d (float,float,float,float) t127' | Select-Object -Unique)
    $expectedBindings = @($expectedBindings + 'dcl_resource_texturecube (float,float,float,float) t106' | Select-Object -Unique)
    foreach ($slot in 100,101,102,103,104,105) {
        $expectedBindings = @($expectedBindings + "dcl_resource_texture2d (float,float,float,float) t$slot" | Select-Object -Unique)
    }
    if (Compare-Object $expectedBindings $compiledBindings -CaseSensitive) {
        Write-Warning ('Skipped {0:x8} because its D3D11 resource declarations differ.' -f $technique)
        $compatible = $false
    }
    if ($compatible) {
        $validated.Add((Get-Item -LiteralPath $temporary))
        $techniqueManifest.Add(('{0:x8} {1}' -f $technique, $shaderId))
        '{0:x8} {1}' -f $technique, $shaderId
    }
}
if ($validated.Count -ne 96) {
    throw "Expected all 96 Lighting variants to pass the interface check. Passed $($validated.Count)."
}
if ($VerifyStaged) {
    if (Compare-Object (Get-Content -LiteralPath (Join-Path $OutputDirectory 'techniques.txt')) $techniqueManifest) {
        throw 'Staged mappings differ from the Skyrim archive.'
    }
    "Verified all $($validated.Count) staged Lighting variants against the Skyrim archive."
    return
}
$null = New-Item -ItemType Directory -Path $OutputDirectory -Force
$manifest = Join-Path $OutputDirectory 'generated-shaders.txt'
$names = @($validated.Name)
foreach ($file in $validated) { Copy-Item -LiteralPath $file.FullName -Destination $OutputDirectory -Force }
if (Test-Path -LiteralPath $manifest) {
    foreach ($name in Get-Content -LiteralPath $manifest) {
        $previous = Join-Path $OutputDirectory $name
        if ($name -cmatch '^[0-9a-f]{32}\.cso$' -and $name -cnotin $names -and (Test-Path -LiteralPath $previous -PathType Leaf)) {
            Remove-Item -LiteralPath $previous
        }
    }
}
[IO.File]::WriteAllLines([IO.Path]::GetFullPath($manifest), [string[]]$names)
[IO.File]::WriteAllLines([IO.Path]::GetFullPath((Join-Path $OutputDirectory 'techniques.txt')), $techniqueManifest)
"Compiled and checked $($validated.Count) shader variants."
