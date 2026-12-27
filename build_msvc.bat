@echo off
rem Build every plugin with MSVC (x64). Output: build\
setlocal
cd /d "%~dp0"
set VCVARS=
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath 2^>nul`) do set VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat
if not defined VCVARS set VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul || exit /b 1
if not exist build mkdir build
set CFLAGS=/nologo /O2 /W3 /MT /LD /Iinclude /D_CRT_SECURE_NO_WARNINGS /Fobuild\
for %%p in (minimap lodlights limits density events drawdistance modmenu mousefix) do (
    cl %CFLAGS% plugins\%%p\%%p.c /Febuild\%%p.dll /link user32.lib || exit /b 1
)
del /q build\*.obj build\*.exp build\*.lib 2>nul
echo BUILD OK
