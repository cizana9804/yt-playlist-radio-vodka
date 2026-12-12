@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo ============================================================
echo  YT Playlist Radio - VODKA bridge  /  puente para VODKA
echo  Build script - Windows x64 (MSVC)
echo ============================================================
echo.

rem ---------------------------------------------------------------
rem  Locate cl.exe: already in PATH, or through Visual Studio.
rem  Busca cl.exe: en el PATH o a traves de Visual Studio.
rem ---------------------------------------------------------------
where cl >nul 2>nul
if %errorlevel%==0 goto :have_cl

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :no_vs

set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH goto :no_vs

echo Using Visual Studio / Usando Visual Studio: %VSPATH%
call "%VSPATH%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo >nul
if errorlevel 1 goto :no_vs

:have_cl
if not exist build mkdir build

echo Compiling / Compilando...
cl /nologo /std:c++17 /EHsc /MT /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /LD ^
   src\shim.cpp src\host_impl.cpp ^
   /Fo:build\ /Fe:build\gta6-custom-radio.asi ^
   /link /SUBSYSTEM:WINDOWS /RELEASE user32.lib

if errorlevel 1 (
    echo.
    echo BUILD FAILED / COMPILACION FALLIDA
    pause
    exit /b 1
)

echo.
echo OK: build\gta6-custom-radio.asi
echo.
echo Next / Siguiente:
echo  1. Rename the ORIGINAL mods\gta6-custom-radio.asi to gta6-custom-radio-core.dll
echo     Renombra el .asi ORIGINAL de mods\ a gta6-custom-radio-core.dll
echo  2. Copy build\gta6-custom-radio.asi into mods\
echo     Copia build\gta6-custom-radio.asi a mods\
echo.
pause
exit /b 0

:no_vs
echo.
echo ERROR: Visual Studio with the C++ workload was not found.
echo ERROR: no se encontro Visual Studio con las herramientas de C++.
echo.
echo Install Visual Studio 2019/2022/2026 with "Desktop development with C++".
echo Instala Visual Studio con la carga "Desarrollo para el escritorio con C++".
echo.
pause
exit /b 1
