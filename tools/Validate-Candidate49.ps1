param(
    [Parameter(Mandatory)][string]$MsvcRoot,
    [Parameter(Mandatory)][string]$SdkRoot,
    [Parameter(Mandatory)][string]$ShaderArchive
)

$ErrorActionPreference='Stop'
$msvc = (Resolve-Path -LiteralPath $MsvcRoot).ProviderPath
$sdk = (Resolve-Path -LiteralPath $SdkRoot).ProviderPath
$archive = (Resolve-Path -LiteralPath $ShaderArchive).ProviderPath
$src=Split-Path $PSScriptRoot
$stage=Join-Path (Split-Path $src) 'v0.49-candidate'
$old=Join-Path (Split-Path $src) 'v0.48-candidate'
$report=Join-Path $stage 'Validation'
$work=Join-Path $stage 'qa'
New-Item -ItemType Directory -Force $report,"$work\Data\SKSE\Plugins" | Out-Null
Set-Location $work
$cl="$msvc\bin\Hostx64\x64\cl.exe"
$opts=@('/nologo','/std:c++20','/utf-8','/EHsc','/O2','/MT',"/I$msvc\include","/I$stage\obj")
foreach($i in 'um','ucrt','shared','winrt'){$opts+="/I$sdk\Include\10.0.26100.0\$i"}
$link=@('/link',"/LIBPATH:$msvc\lib\x64","/LIBPATH:$sdk\Lib\10.0.26100.0\um\x64","/LIBPATH:$sdk\Lib\10.0.26100.0\ucrt\x64",'d3d11.lib','d3dcompiler.lib','user32.lib','dxgi.lib','shell32.lib','ole32.lib')
$objs='MaterialBinding','Plugin','TextureReload','DynamicProbe','LightingSettings','DiffuseIrradiance','NifMaterialReload'
foreach($probe in 'CheckRoomReflection','CheckIni49','CheckRoomSlots','MaterialProbe','ShaderRoutingProbe'){
 $skip=@{CheckRoomReflection='LightingSettings';CheckIni49='LightingSettings';CheckRoomSlots='MaterialBinding';ShaderRoutingProbe='Plugin'}[$probe]
 $rest=@($objs|Where-Object {$_ -ne $skip}|ForEach-Object {"$stage\obj\$_.obj"})
 & $cl @opts "$src\tools\$probe.cpp" @rest @link "/OUT:$work\$probe.exe"
 if($LASTEXITCODE){throw "$probe build failed"}
}
function Run([string]$name,[string]$exe,[string[]]$arguments){
 & $exe @arguments *> "$report\$name.txt"
 if($LASTEXITCODE){throw "$name failed"}
}
Run ini "$work\CheckRoomReflection.exe" @()
$iniWork=Join-Path $work ("ini-"+[guid]::NewGuid().ToString("N"))
$null=New-Item -ItemType Directory -Path $iniWork
Push-Location $iniWork
try { Run ini-lossless "$work\CheckIni49.exe" @() } finally { Pop-Location }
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
foreach($rev in '48a','49a','49b','48b','48c','49c','49d','48d','48e','49e'){
 $file=if($rev.StartsWith('48')){$prev}else{$sh}
 Run "bench-$rev" "$work\MaterialProbe.exe" @('--material-conformance',$vs,$file)
}
Remove-Item Env:NATIVEPBR_ROOM_BENCH
'PASS'
