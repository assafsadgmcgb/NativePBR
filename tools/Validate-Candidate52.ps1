param(
    [Parameter(Mandatory)][string]$MsvcRoot,
    [Parameter(Mandatory)][string]$SdkRoot,
    [Parameter(Mandatory)][string]$ShaderArchive,
    [Parameter(Mandatory)][string]$HairModel,
    [Parameter(Mandatory)][string]$ControlModel
)

$ErrorActionPreference='Stop'
$msvc = (Resolve-Path -LiteralPath $MsvcRoot).ProviderPath
$sdk = (Resolve-Path -LiteralPath $SdkRoot).ProviderPath
$archive = (Resolve-Path -LiteralPath $ShaderArchive).ProviderPath
$hair = (Resolve-Path -LiteralPath $HairModel).ProviderPath
$control = (Resolve-Path -LiteralPath $ControlModel).ProviderPath
$src=Split-Path $PSScriptRoot
$stage=Join-Path (Split-Path $src) 'v0.52-candidate'
$old=Join-Path (Split-Path $src) 'v0.51-candidate'
$report=Join-Path $stage 'Validation'
$work=Join-Path $stage 'qa'
New-Item -ItemType Directory -Force $report,"$work\Data\SKSE\Plugins" | Out-Null
Set-Location $work
$cl="$msvc\bin\Hostx64\x64\cl.exe"
$opts=@('/nologo','/std:c++20','/utf-8','/EHsc','/O2','/MT',"/I$msvc\include","/I$stage\obj")
foreach($i in 'um','ucrt','shared','winrt'){$opts+="/I$sdk\Include\10.0.26100.0\$i"}
$link=@('/link',"/LIBPATH:$msvc\lib\x64","/LIBPATH:$sdk\Lib\10.0.26100.0\um\x64","/LIBPATH:$sdk\Lib\10.0.26100.0\ucrt\x64",'d3d11.lib','d3dcompiler.lib','user32.lib','dxgi.lib','shell32.lib','ole32.lib')
$objs='MaterialBinding','Plugin','TextureReload','DynamicProbe','LightingSettings','DiffuseIrradiance','NifMaterialReload'
foreach($probe in 'CheckRoomReflection','CheckIni50','CheckRoomSlots','MaterialProbe','ShaderRoutingProbe','BlackShineProbe','CheckHairProtection50','CheckProbeHistory50','CheckRoomEquivalence52'){
 $skip=@{CheckRoomReflection='LightingSettings';CheckIni50='LightingSettings';CheckProbeHistory50='DynamicProbe';CheckRoomSlots='MaterialBinding';ShaderRoutingProbe='Plugin'}[$probe]
 $rest=@($objs|Where-Object {$_ -ne $skip}|ForEach-Object {"$stage\obj\$_.obj"})
 if($probe -eq 'CheckProbeHistory50'){
   & $cl @opts '/Gy' "$src\tools\$probe.cpp" @link '/OPT:REF' "/OUT:$work\$probe.exe"
 }else{
   & $cl @opts "$src\tools\$probe.cpp" @rest @link "/OUT:$work\$probe.exe"
 }
 if($LASTEXITCODE){throw "$probe build failed"}
}
function Run([string]$name,[string]$exe,[string[]]$arguments){
 & $exe @arguments *> "$report\$name.txt"
 if($LASTEXITCODE){throw "$name failed"}
}
$guard="$work\StartupGuardProbe.exe"
& $cl @opts "$src\tools\StartupGuardProbe.cpp" @link "/OUT:$guard"
if($LASTEXITCODE){throw 'StartupGuardProbe build failed'}
$guardWork=Join-Path $work ('startup-'+[guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path $guardWork
$dll=Join-Path $stage 'SKSE\Plugins\NativePBR.dll'
Push-Location $guardWork
try {
  foreach($case in 'no-messaging','rejected','missing-shaders'){Run "startup-$case" $guard @($dll,$case,(Join-Path $guardWork "$case.log"))}
  $null=New-Item -ItemType Directory -Path 'Data\SKSE\Plugins' -Force
  Copy-Item -LiteralPath (Join-Path $stage 'SKSE\Plugins\NativePBR') -Destination 'Data\SKSE\Plugins' -Recurse
  Run 'startup-layout' $guard @($dll,'layout',(Join-Path $guardWork 'layout.log'))
} finally {Pop-Location}
Run ini "$work\CheckRoomReflection.exe" @()
$iniWork=Join-Path $work ("ini-"+[guid]::NewGuid().ToString("N"))
$null=New-Item -ItemType Directory -Path $iniWork
Push-Location $iniWork
try { Run ini-lossless "$work\CheckIni50.exe" @() } finally { Pop-Location }
Run room-slots "$work\CheckRoomSlots.exe" @("$src\tools\fixtures\roof_ibl.dds")
$vs="$src\tools\MaterialProbeVS.hlsl"
$id='a57e5f276bf730d42d1dea39dc5d66e6'
$shaderRoot="$stage\SKSE\Plugins\NativePBR"
$prior="$old\SKSE\Plugins\NativePBR"
foreach($variant in 'Advanced','Basic','Dry'){
 $dir=if($variant -eq 'Advanced'){$shaderRoot}else{"$shaderRoot\$variant"}
 $baseline=if($variant -eq 'Advanced'){$prior}else{"$prior\$variant"}
 $names=@(Get-ChildItem $dir -Filter '*.cso' -Name | Sort-Object)
 if($names.Count -ne 96 -or (Compare-Object $names @(Get-ChildItem $baseline -Filter '*.cso' -Name|Sort-Object))){throw "$variant coverage"}
 & "$src\tools\Test-ShaderCreation.ps1" -ShaderDirectory $dir > "$report\$variant-creation.txt"
 $arglist=@('--material-conformance',$vs,"$dir\$id.cso")
 if($variant -ne 'Advanced'){$arglist+=$variant.ToLowerInvariant()}
 Run "$variant-conformance" "$work\MaterialProbe.exe" $arglist
}
$sh="$shaderRoot\$id.cso"
$prev="$prior\$id.cso"
Run probe-history "$work\CheckProbeHistory50.exe" @()
foreach($variant in 'Advanced','Basic','Dry'){
  $pre=if($variant -eq 'Advanced'){$prior}else{"$prior\$variant"}
  $next=if($variant -eq 'Advanced'){$shaderRoot}else{"$shaderRoot\$variant"}
  Run "material-controls-$variant" "$work\BlackShineProbe.exe" @($vs,"$pre\$id.cso","$next\$id.cso")
  Run "room-equivalence-$variant" "$work\CheckRoomEquivalence52.exe" @($vs,"$pre\$id.cso","$next\$id.cso")
}
Run hair-protection "$work\CheckHairProtection50.exe" @($hair,$control,"$work\hair-should-not-exist.nif")
foreach($name in 'lighting-calibration','dynamic-probe'){Run $name "$work\MaterialProbe.exe" @("--$name",$vs,$sh)}
foreach($name in 'compare-point-lighting','clearcoat','lighting-equivalent'){Run $name "$work\MaterialProbe.exe" @("--$name",$vs,$prev,$sh)}
$bytes=[IO.File]::ReadAllBytes($archive)
$key=[Text.Encoding]::Latin1.GetString(([Text.Encoding]::ASCII.GetBytes('DXBC')+[Convert]::FromHexString($id)))
$offset=[Text.Encoding]::Latin1.GetString($bytes).IndexOf($key,[StringComparison]::Ordinal)
if($offset -lt 0){throw 'original DXBC missing'}
$length=[BitConverter]::ToInt32($bytes,$offset+24)
[IO.File]::WriteAllBytes("$work\original.cso",[byte[]]$bytes[$offset..($offset+$length-1)])
Run routing "$work\ShaderRoutingProbe.exe" @("$work\original.cso",$sh)
& "$src\tools\Compile-Shader.ps1" -LoadCompilerOnly
Set-Content "$report\dxbc-room.txt" "Representative technique $id"
foreach($variant in 'Advanced','Basic','Dry'){
 $sub=if($variant -eq 'Advanced'){''}else{"\$variant"}
 foreach($root in $prior,$shaderRoot){
  $asm=[NativePbr.ShaderCompiler]::Disassemble([IO.File]::ReadAllBytes("$root$sub\$id.cso"))
  $matches=[regex]::Matches($asm,'(?m)^\s*resinfo[^\r\n]*\bt10[789]\b[^\r\n]*|^\s*resinfo[^\r\n]*\bt110\b[^\r\n]*')
  "$variant $root room resinfo sites=$($matches.Count) $([regex]::Match($asm,'Approximately [0-9]+ instruction slots').Value) $([regex]::Match($asm,'dcl_temps [0-9]+').Value)" | Add-Content "$report\dxbc-room.txt"
 }
}
$env:NATIVEPBR_ROOM_BENCH='1'
foreach($rev in '51a','52a','52b','51b','51c','52c','52d','51d','51e','52e'){
 $file=if($rev.StartsWith('51')){$prev}else{$sh}
 Run "bench-$rev" "$work\MaterialProbe.exe" @('--material-conformance',$vs,$file)
}
Remove-Item Env:NATIVEPBR_ROOM_BENCH
'PASS'
