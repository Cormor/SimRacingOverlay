@echo off
setlocal
set "MSVC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207"
set "KIT=C:\Program Files (x86)\Windows Kits\10"
set "KITVER=10.0.26100.0"

set "PATH=%MSVC%\bin\Hostx64\x64;%KIT%\bin\%KITVER%\x64;%PATH%"
set "INCLUDE=%MSVC%\include;%KIT%\Include\%KITVER%\ucrt;%KIT%\Include\%KITVER%\shared;%KIT%\Include\%KITVER%\um"
set "LIB=%MSVC%\lib\x64;%KIT%\Lib\%KITVER%\ucrt\x64;%KIT%\Lib\%KITVER%\um\x64"

set "ROOT=C:\Users\12984\Documents\AI\SimRacingOverlay\native-v2"
set "OUT=%ROOT%\build"
if not exist "%OUT%" mkdir "%OUT%"

echo === Step 1: Pack payload.cab (LZX21) ===
python "%ROOT%\pack_cab.py"
if errorlevel 1 exit /b 1

echo === Step 2: Compile resources.rc ===
rc /nologo /c 65001 /fo "%OUT%\resources.res" "%ROOT%\resources.rc"
if errorlevel 1 exit /b 1

echo === Step 3: Compile SimRacingOverlay.exe ===
cl /nologo /std:c++20 /O1 /Os /GL /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR ^
   /I "%ROOT%" ^
   "%ROOT%\main.cpp" ^
   "%OUT%\resources.res" ^
   /Fe:"%OUT%\SimRacingOverlay.exe" ^
   /Fo:"%OUT%\\" ^
   /link /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF user32.lib gdi32.lib shell32.lib shlwapi.lib setupapi.lib ole32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo === Done ===
dir "%OUT%\payload.cab" "%OUT%\SimRacingOverlay.exe"
