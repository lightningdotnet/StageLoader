@echo off
rem Builds build\version.dll (the mod) plus two test tools, build\modhost.exe and build\sngc.exe.
rem Needs Visual Studio 2022 or newer (or its Build Tools) with the C++ workload.
setlocal
cd /d "%~dp0"

if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1

:build
if not exist build\dll mkdir build\dll
if not exist build\host mkdir build\host
if not exist build\sngc mkdir build\sngc
set CORE=src\core\source.cpp src\core\midi.cpp src\core\song_build.cpp src\core\import_midi.cpp src\core\import_chart.cpp src\core\compile.cpp src\core\opus_stream.cpp src\core\library.cpp
set MOD=src\dll\mod.cpp src\dll\startup.cpp src\dll\hook.cpp src\dll\il2cpp.cpp src\dll\log.cpp src\dll\game.cpp src\dll\online.cpp src\dll\registry.cpp src\dll\nodes.cpp src\dll\songlib.cpp src\dll\audio.cpp
set FLAGS=/nologo /std:c++17 /O2 /EHsc /W3 /utf-8 /MT /Zi /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE
ml64 /nologo /c /Fobuild\dll\version_stubs.obj src\dll\version_stubs.asm >nul || exit /b 1
cl %FLAGS% /LD /Fobuild\dll\ /Fdbuild\dll\ /Fe:build\version.dll src\dll\dllmain.cpp %MOD% %CORE% build\dll\version_stubs.obj ^
  /link /DEF:src\dll\version.def /DEBUG /OPT:REF /OPT:ICF /PDB:build\version.pdb || exit /b 1
cl %FLAGS% /Fobuild\host\ /Fdbuild\host\ /Fe:build\modhost.exe tools\modhost.cpp %MOD% %CORE% /link /DEBUG || exit /b 1
cl %FLAGS% /Fobuild\sngc\ /Fdbuild\sngc\ /Fe:build\sngc.exe tools\sngc.cpp %CORE% /link /DEBUG || exit /b 1
echo.
echo Built build\version.dll
exit /b 0

:novs
echo Couldn't find Visual Studio with the C++ tools. Install it, or run this from an
echo "x64 Native Tools Command Prompt".
exit /b 1
