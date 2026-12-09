@echo off
rem Builds TrackMixer.ax (x64) and the test harness.
rem Needs Visual Studio 2019+ or Build Tools with "C++ x64/x86 build tools" and a Windows SDK.
setlocal enableextensions
set "ROOT=%~dp0"
set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x64"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" ( echo vswhere.exe not found - install Visual Studio Build Tools & exit /b 1 )
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR ( echo C++ build tools not found & exit /b 1 )
if /i "%ARCH%"=="x86" ( set "VCARCH=x64_x86" ) else ( set "VCARCH=x64" )
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" %VCARCH% >nul || exit /b 1

set "OBJ=%ROOT%obj\%ARCH%"
set "BIN=%ROOT%bin\%ARCH%"
if not exist "%OBJ%\bc" mkdir "%OBJ%\bc"
if not exist "%OBJ%\src" mkdir "%OBJ%\src"
if not exist "%OBJ%\test" mkdir "%OBJ%\test"
if not exist "%BIN%" mkdir "%BIN%"

set "CFLAGS=/nologo /c /O2 /MT /EHsc /std:c++17 /W3 /GS /Zc:wchar_t /DUNICODE /D_UNICODE /DWIN32 /D_WINDOWS /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%third_party\baseclasses""

if not exist "%OBJ%\strmbase.lib" (
  echo [1/3] DirectShow base classes
  cl %CFLAGS% /wd4996 /wd4312 /wd4244 /wd4267 /Fo"%OBJ%\bc\\" "%ROOT%third_party\baseclasses\*.cpp" >"%OBJ%\bc.log" 2>&1 || ( type "%OBJ%\bc.log" & exit /b 1 )
  lib /nologo /OUT:"%OBJ%\strmbase.lib" "%OBJ%\bc\*.obj" || exit /b 1
)

echo [2/3] TrackMixer.ax
del /q "%OBJ%\src\*.obj" 2>nul
cl %CFLAGS% /utf-8 /DNOMINMAX /Fo"%OBJ%\src\\" "%ROOT%src\*.cpp" || exit /b 1
rc /nologo /fo"%OBJ%\src\TrackMixer.res" "%ROOT%src\TrackMixer.rc" || exit /b 1
link /nologo /DLL /DEF:"%ROOT%src\TrackMixer.def" /OUT:"%BIN%\TrackMixer.ax" "%OBJ%\src\*.obj" "%OBJ%\src\TrackMixer.res" "%OBJ%\strmbase.lib" ^
  strmiids.lib winmm.lib mfplat.lib mfreadwrite.lib mfuuid.lib ole32.lib oleaut32.lib uuid.lib user32.lib gdi32.lib gdiplus.lib ^
  comctl32.lib shell32.lib shlwapi.lib advapi32.lib dwmapi.lib uxtheme.lib || exit /b 1

echo [3/3] test harness
cl %CFLAGS% /utf-8 /DNOMINMAX /Fo"%OBJ%\test\\" "%ROOT%tests\harness.cpp" || exit /b 1
link /nologo /OUT:"%BIN%\harness.exe" "%OBJ%\test\harness.obj" "%OBJ%\strmbase.lib" strmiids.lib winmm.lib ole32.lib oleaut32.lib uuid.lib user32.lib advapi32.lib || exit /b 1

echo OK: "%BIN%\TrackMixer.ax"
exit /b 0
