@echo off
setlocal EnableDelayedExpansion

for %%I in ("%~dp0..") do set "REPO=%%~fI"
set "ROOT=%REPO%\native-v2"
set "OUT=%ROOT%\build"
set "STAGED=%OUT%\staged-runtime"
set "WV2INC=%REPO%\build\webview2-sdk"
set "VRINC=%REPO%\build\vr-sdk\include"
set "LZMAINC=%REPO%\build\lzma-sdk"
set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"

rem Auto-detect Visual Studio / Build Tools MSVC toolchain via vswhere
set "VSINSTALL="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :after_vswhere
for /f "usebackq delims=" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%V"
:after_vswhere

set "MSVC="
if not defined VSINSTALL goto :try_default_msvc
if not exist "%VSINSTALL%\VC\Tools\MSVC" goto :try_default_msvc
for /f "delims=" %%M in ('dir /b /ad /on "%VSINSTALL%\VC\Tools\MSVC"') do set "MSVC=%VSINSTALL%\VC\Tools\MSVC\%%M"
:try_default_msvc
if defined MSVC goto :msvc_ready
set "DEF_BT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
if not exist "%DEF_BT%" goto :msvc_missing
for /f "delims=" %%M in ('dir /b /ad /on "%DEF_BT%"') do set "MSVC=%DEF_BT%\%%M"
if defined MSVC goto :msvc_ready
:msvc_missing
echo ERROR: Visual Studio C++ x64 Build Tools not found.
exit /b 1
:msvc_ready

rem Auto-detect latest installed Windows 10/11 SDK
set "KIT=C:\Program Files (x86)\Windows Kits\10"
set "KITVER="
if not exist "%KIT%\Include" goto :sdk_missing
for /f "delims=" %%K in ('dir /b /ad /on "%KIT%\Include\10.*"') do (
    if exist "%KIT%\Lib\%%K\um\x64\user32.lib" set "KITVER=%%K"
)
if defined KITVER goto :sdk_ready
:sdk_missing
echo ERROR: Windows 10/11 SDK not found under %KIT%.
exit /b 1
:sdk_ready

set "PATH=%MSVC%\bin\Hostx64\x64;%KIT%\bin\%KITVER%\x64;%PATH%"
set "INCLUDE=%MSVC%\include;%KIT%\Include\%KITVER%\ucrt;%KIT%\Include\%KITVER%\shared;%KIT%\Include\%KITVER%\um;%KIT%\Include\%KITVER%\winrt"
set "LIB=%MSVC%\lib\x64;%KIT%\Lib\%KITVER%\ucrt\x64;%KIT%\Lib\%KITVER%\um\x64"

if not exist "%OUT%" mkdir "%OUT%"
if not exist "%STAGED%" mkdir "%STAGED%"

rem Read version from repository root VERSION file for PE VersionInfo consistency
set "APPVER=1.9.2"
if not exist "%REPO%\VERSION" goto :ver_loaded
for /f "usebackq tokens=1 delims= " %%V in ("%REPO%\VERSION") do set "APPVER=%%V"
:ver_loaded
for /f "tokens=1-3 delims=." %%A in ("%APPVER%") do (
    set "VER_MAJ=%%A"
    set "VER_MIN=%%B"
    set "VER_PAT=%%C"
)
if not defined VER_MAJ set "VER_MAJ=1"
if not defined VER_MIN set "VER_MIN=9"
if not defined VER_PAT set "VER_PAT=2"
set "VER_COMMA=%VER_MAJ%,%VER_MIN%,%VER_PAT%,0"
echo === Building SimRacingOverlay %APPVER% (SDK=%KITVER%) ===

echo === Step 1: Build Bridge / FH6 / Lifecycle from latest C# source ===
"%CSC%" /nologo /optimize+ /target:winexe /platform:x86 "/out:%STAGED%\SimRacingBridge.exe" ^
  /reference:System.Web.Extensions.dll /reference:System.Management.dll ^
  "/reference:%REPO%\runtime\SharpDX.dll" "/reference:%REPO%\runtime\SharpDX.DirectInput.dll" ^
  "%REPO%\src\Bridge.cs" "%REPO%\src\LifecyclePaths.cs" "%REPO%\src\PhysicsTelemetry.cs" ^
  "%REPO%\src\IRacingTelemetry.cs" "%REPO%\src\TelemetryEventStream.cs" "%REPO%\src\SimHubTelemetry.cs" ^
  "%REPO%\src\NativeMotionTelemetry.cs" "%REPO%\src\NativeUdpTelemetry.cs" ^
  "%REPO%\src\HorizonGameEndpoint.cs" "%REPO%\src\HorizonUdpRelay.cs" "%REPO%\src\TelemetrySourceSelection.cs"
if errorlevel 1 exit /b 1

"%CSC%" /nologo /optimize+ /target:winexe /platform:anycpu "/win32icon:%REPO%\assets\app.ico" ^
  "/out:%STAGED%\SimRacingHorizonLocalCopy.exe" ^
  "%REPO%\src\HorizonLocalCopy.cs" "%REPO%\src\HorizonGameEndpoint.cs"
if errorlevel 1 exit /b 1

"%CSC%" /nologo /optimize+ /target:library /platform:anycpu "/out:%STAGED%\OverlayLifecycle.dll" ^
  /reference:System.Management.dll "%REPO%\src\LifecyclePaths.cs"
if errorlevel 1 exit /b 1

set "SIMHUB_DIR=C:\Program Files (x86)\SimHub"
if not exist "%SIMHUB_DIR%\SimHub.Plugins.dll" goto :after_simhub
echo === Step 1b: Build SimHub plugin ===
"%CSC%" /nologo /optimize+ /target:library /platform:anycpu "/out:%STAGED%\SimRacingOverlay.SimHub.dll" ^
  /reference:System.Web.Extensions.dll ^
  "/reference:%SIMHUB_DIR%\SimHub.Plugins.dll" ^
  "/reference:%SIMHUB_DIR%\GameReaderCommon.dll" ^
  "%REPO%\src\SimHubPlugin.cs"
if errorlevel 1 exit /b 1
:after_simhub

echo === Step 2: Build slim OpenXR Layer (/O1 /Os /GL /GR- /Gy /Gw /MT + Windows UCRT) ===
cl /nologo /std:c++17 /EHsc /O1 /Os /GL /GR- /Gy /Gw /Zc:inline /MT /W4 /WX /I"%VRINC%" ^
  /Fo"%OUT%\Layer.obj" /Fe"%STAGED%\SimRacingOpenXR.dll" "%REPO%\src\vr\Layer.cpp" ^
  /link /DLL /LTCG /OPT:REF /OPT:ICF=10 /NODEFAULTLIB:libucrt.lib ucrt.lib /IMPLIB:"%OUT%\SimRacingOpenXR.lib"
if errorlevel 1 exit /b 1
copy /y "%REPO%\src\vr\SimRacingOpenXR.json" "%STAGED%\SimRacingOpenXR.json" >nul

set "PY=python"
if exist "C:\Python314\python.exe" set "PY=C:\Python314\python.exe"
echo === Step 3: Pack LZMA1 full payload (with wheel and QR) and audit payload (without wheel and QR) ===
"%PY%" "%ROOT%\pack_payload.py" --root "%REPO%" --staged-runtime "%STAGED%" --output "%OUT%\payload.sro" --report "%OUT%\payload-full.json"
if errorlevel 1 exit /b 1
"%PY%" "%ROOT%\pack_payload.py" --root "%REPO%" --staged-runtime "%STAGED%" --output "%OUT%\payload-nomedia.sro" --report "%OUT%\payload-nomedia.json" --exclude-media
if errorlevel 1 exit /b 1

echo === Step 4: Compile resources (full and nomedia) ===
rc /nologo /c 65001 /DSRO_VER_COMMA=%VER_COMMA% /DSRO_VER_STR=\"%APPVER%\" /fo "%OUT%\resources.res" "%ROOT%\resources.rc"
if errorlevel 1 exit /b 1
rc /nologo /c 65001 /DSRO_NOMEDIA_BUILD /DSRO_VER_COMMA=%VER_COMMA% /DSRO_VER_STR=\"%APPVER%\" /fo "%OUT%\resources-nomedia.res" "%ROOT%\resources.rc"
if errorlevel 1 exit /b 1

echo === Step 5: Compile LzmaDec.c and native C++20 host objects (/O1 /Os /GL /GR- /EHs-c- /Gy /Gw /MT + Windows UCRT) ===
cl /nologo /O1 /Os /GL /Gy /Gw /MT /I"%LZMAINC%" /c "%LZMAINC%\LzmaDec.c" /Fo"%OUT%\LzmaDec.obj"
if errorlevel 1 exit /b 1

set "CFLAGS=/nologo /std:c++20 /O1 /Os /GL /GR- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_USE_STD_VECTOR_ALGORITHMS=0 /Gy /Gw /Zc:inline /MT /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR /I"%WV2INC%" /I"%LZMAINC%" /I"%VRINC%" /I"%ROOT%\src""
cl %CFLAGS% /c "%ROOT%\src\json.cpp" "%ROOT%\src\main.cpp" "%ROOT%\src\payload.cpp" "%ROOT%\src\tray_icon.cpp" "%ROOT%\src\hotkeys.cpp" "%ROOT%\src\ipc_server.cpp" "%ROOT%\src\winhttp_client.cpp" "%ROOT%\src\services.cpp" "%ROOT%\src\vr_host_mode.cpp" /Fo"%OUT%\\"
if errorlevel 1 exit /b 1

set "OBJS="%OUT%\LzmaDec.obj" "%OUT%\json.obj" "%OUT%\main.obj" "%OUT%\payload.obj" "%OUT%\tray_icon.obj" "%OUT%\hotkeys.obj" "%OUT%\ipc_server.obj" "%OUT%\winhttp_client.obj" "%OUT%\services.obj" "%OUT%\vr_host_mode.obj""
set "LIBS="%WV2INC%\WebView2LoaderStatic.lib" ucrt.lib user32.lib gdi32.lib shell32.lib shlwapi.lib ole32.lib advapi32.lib dwmapi.lib shcore.lib comdlg32.lib winhttp.lib crypt32.lib bcrypt.lib ws2_32.lib version.lib"

echo === Step 6: Link full SimRacingOverlay.exe and audit SimRacingOverlay-NoMedia.exe ===
link /nologo /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF=10 /NODEFAULTLIB:libucrt.lib %OBJS% "%OUT%\resources.res" /OUT:"%OUT%\SimRacingOverlay.exe" %LIBS%
if errorlevel 1 exit /b 1
link /nologo /SUBSYSTEM:WINDOWS /LTCG /OPT:ICF=10 /OPT:REF /NODEFAULTLIB:libucrt.lib /MAP:"%OUT%\nomedia.map" %OBJS% "%OUT%\resources-nomedia.res" /OUT:"%OUT%\SimRacingOverlay-NoMedia.exe" %LIBS%
if errorlevel 1 exit /b 1

echo === Build Succeeded ===
dir "%OUT%\payload.sro" "%OUT%\payload-nomedia.sro" "%OUT%\SimRacingOverlay.exe" "%OUT%\SimRacingOverlay-NoMedia.exe"
