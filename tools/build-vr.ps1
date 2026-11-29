param([Parameter(Mandatory=$true)][string]$OutputPath)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$OutputPath=[IO.Path]::GetFullPath($OutputPath)
$cache=Join-Path $root 'build\vr-sdk'
$openxr='https://raw.githubusercontent.com/KhronosGroup/OpenXR-SDK/release-1.1.53/'
$openvr='https://raw.githubusercontent.com/ValveSoftware/openvr/v2.12.14/'
$files=[ordered]@{
 'include/openxr/openxr.h'=@(($openxr+'include/openxr/openxr.h'),'6583dbced9d84b46f493d8de4f8500723eb72b0a01a385172e1ad43e0fc4b319')
 'include/openxr/openxr_loader_negotiation.h'=@(($openxr+'include/openxr/openxr_loader_negotiation.h'),'07af7fb1a156b42ad0aba72b9fbd812b24a8ee2e3fb24e80d4ae31cdcc96b6bb')
 'include/openxr/openxr_platform.h'=@(($openxr+'include/openxr/openxr_platform.h'),'e5576a710cbfb648419a3da2ed1395bce57adf96893b776e61e1546603d56b66')
 'include/openxr/openxr_platform_defines.h'=@(($openxr+'include/openxr/openxr_platform_defines.h'),'59a5369c34013beeea505aa0465768acad558ac016bab3320780e2a653a07bfb')
 'openxr-LICENSE.txt'=@(($openxr+'LICENSE'),'cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30')
 'include/openvr.h'=@(($openvr+'headers/openvr.h'),'0c217387163b6e2b7712a9bb650085f4dc8546041270bb3e2d726901a025dc93')
 'openvr_api.lib'=@(($openvr+'lib/win64/openvr_api.lib'),'a0bf57c5920f569e8d21ab3e5bc95bac4b73e2016217f8b5b93495a2a7197bbb')
 'openvr_api.dll'=@(($openvr+'bin/win64/openvr_api.dll'),'e61701f75930b4c47615d17f5901ca62edf1a948f5ea804d4cbbdc94ad2e6e2e')
 'openvr-LICENSE.txt'=@(($openvr+'LICENSE'),'f56ff606104d4ef18e617921a75c73ad73b5a1a1d70c69590c29de16919e04ad')
}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$toolchain=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$toolchain){throw 'The VR components require Visual Studio Build Tools with C++ x64 and Windows SDK.'}
$vcvars=Join-Path $toolchain 'VC\Auxiliary\Build\vcvars64.bat'
New-Item -ItemType Directory -Force $cache,$OutputPath | Out-Null
foreach($name in $files.Keys){
 $url,$digest=$files[$name]
 $file=Join-Path $cache $name
 if((Test-Path -LiteralPath $file) -and (Get-FileHash -LiteralPath $file).Hash -ieq $digest){continue}
 New-Item -ItemType Directory -Force (Split-Path $file)|Out-Null
 Invoke-WebRequest -UseBasicParsing $url -OutFile ($file+'.download')
 if((Get-FileHash -LiteralPath ($file+'.download')).Hash -ine $digest){throw ('VR SDK hash mismatch: '+$name)}
 Move-Item -Force -LiteralPath ($file+'.download') -Destination $file
}

$native=Join-Path $root 'src\vr'
$commands=@"
@echo off
call "$vcvars"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /MT /W4 /WX /I"$cache\include" /Fo"$cache\Layer.obj" /Fe"$OutputPath\SimRacingOpenXR.dll" "$native\Layer.cpp" /link /DLL /IMPLIB:"$cache\SimRacingOpenXR.lib"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /MT /W4 /WX /I"$cache\include" /Fo"$cache\Host.obj" /Fe"$OutputPath\SimRacingVrHost.exe" "$native\Host.cpp" /link d3d11.lib dxgi.lib "$cache\openvr_api.lib"
exit /b %errorlevel%
"@
$script=Join-Path $cache 'compile.cmd'
[IO.File]::WriteAllText($script,$commands,[Text.Encoding]::Default)
& cmd.exe /d /c $script
if($LASTEXITCODE -ne 0){throw 'VR native compilation failed.'}
foreach($name in @('openvr_api.dll','openvr-LICENSE.txt','openxr-LICENSE.txt')){
 Copy-Item -LiteralPath (Join-Path $cache $name) -Destination $OutputPath -Force
}
Copy-Item -LiteralPath (Join-Path $native 'SimRacingOpenXR.json') -Destination $OutputPath -Force
