@echo off
setlocal EnableExtensions EnableDelayedExpansion
title YT Playlist Radio - VODKA installer
cd /d "%~dp0"

echo ============================================================
echo   YT Playlist Radio - VODKA edition v1.0.0
echo   Instalador / Installer
echo ============================================================
echo.
echo [ES] Este instalador adapta el mod original a VODKA Launcher.
echo [EN] This installer adapts the original mod to VODKA Launcher.
echo.

set "PAYLOAD=%~dp0mods"
if not exist "%PAYLOAD%\gta6-custom-radio.asi" (
    echo [ES] ERROR: faltan los archivos del instalador ^(mods\gta6-custom-radio.asi^).
    echo [EN] ERROR: installer payload missing ^(mods\gta6-custom-radio.asi^).
    echo [ES] Extrae el ZIP completo en una carpeta y vuelve a ejecutarlo.
    echo [EN] Extract the whole ZIP to a folder and run this again.
    goto :fail
)

set "TARGET=%~1"
if not defined TARGET (
    echo [ES] Arrastra aqui la carpeta vodka-win64 ^(la que contiene vodka.exe^) y pulsa Enter.
    echo [EN] Drag the vodka-win64 folder ^(the one with vodka.exe^) here and press Enter.
    echo.
    set /p "TARGET=> "
)
if not defined TARGET goto :fail

if not exist "%TARGET%\vodka.exe" (
    echo.
    echo [ES] ERROR: no encuentro vodka.exe en "%TARGET%".
    echo [EN] ERROR: vodka.exe not found in "%TARGET%".
    goto :fail
)

set "MODS=%TARGET%\mods"
set "CFG=%MODS%\gta6-custom-radio"
if not exist "%MODS%" mkdir "%MODS%"

set "ASI=%MODS%\gta6-custom-radio.asi"
if not exist "%ASI%" (
    echo.
    echo [ES] ERROR: falta el mod ORIGINAL en "%MODS%".
    echo [EN] ERROR: the ORIGINAL mod is missing in "%MODS%".
    echo.
    echo [ES] Descarga primero YT Playlist Radio 1.1.0 y copia su
    echo [ES] plugins\gta6-custom-radio.asi  a  mods\gta6-custom-radio.asi
    echo [EN] Download YT Playlist Radio 1.1.0 first and copy its
    echo [EN] plugins\gta6-custom-radio.asi  to  mods\gta6-custom-radio.asi
    echo.
    echo      https://github.com/dkznnsx/yt-playlist-radio/releases
    goto :fail
)

for %%A in ("%ASI%") do set "ASIZE=%%~zA"
echo [ES] .asi encontrado: %ASIZE% bytes
echo [EN] .asi found:     %ASIZE% bytes
echo.

rem The original VISE plugin is ~1.1 MB; our bridge is ~280 KB.
if !ASIZE! GEQ 500000 (
    echo [ES] Mod original detectado. Creando respaldo y renombrando...
    echo [EN] Original mod detected. Backing up and renaming...
    copy /y "%ASI%" "%MODS%\gta6-custom-radio.asi.original.bak" >nul
    if errorlevel 1 (
        echo [ES] ERROR: no se pudo crear el respaldo. Cierra el juego e intentalo de nuevo.
        echo [EN] ERROR: could not create the backup. Close the game and try again.
        goto :fail
    )
    copy /y "%ASI%" "%MODS%\gta6-custom-radio-core.dll" >nul
    if errorlevel 1 (
        echo [ES] ERROR: no se pudo crear gta6-custom-radio-core.dll.
        echo [EN] ERROR: could not create gta6-custom-radio-core.dll.
        goto :fail
    )
    echo [ES] OK: original respaldado y copiado a gta6-custom-radio-core.dll
    echo [EN] OK: original backed up and copied to gta6-custom-radio-core.dll
) else (
    echo [ES] Aviso: el .asi de mods\ ya parece el puente de VODKA, no el original.
    echo [EN] Warning: mods\.asi already looks like the VODKA bridge, not the original.
    if not exist "%MODS%\gta6-custom-radio-core.dll" (
        echo [ES] ERROR: tampoco existe gta6-custom-radio-core.dll.
        echo [EN] ERROR: gta6-custom-radio-core.dll is missing too.
        echo [ES] Vuelve a descargar el mod original y copialo a mods\ antes de instalar.
        echo [EN] Re-download the original mod and copy it to mods\ before installing.
        goto :fail
    )
    echo [ES] Uso el core existente. Continuando...
    echo [EN] Using the existing core. Continuing...
)
echo.

echo [ES] Copiando el puente VODKA...
echo [EN] Copying the VODKA bridge...
copy /y "%PAYLOAD%\gta6-custom-radio.asi" "%ASI%" >nul
if errorlevel 1 (
    echo [ES] ERROR: no se pudo copiar gta6-custom-radio.asi.
    echo [EN] ERROR: could not copy gta6-custom-radio.asi.
    goto :fail
)

if not exist "%CFG%" mkdir "%CFG%"
if exist "%CFG%\radio.ini" (
    copy /y "%CFG%\radio.ini" "%CFG%\radio.ini.bak-instalador" >nul
    echo [ES] Tu radio.ini anterior se guardo como radio.ini.bak-instalador
    echo [EN] Your previous radio.ini was saved as radio.ini.bak-instalador
)
copy /y "%PAYLOAD%\gta6-custom-radio\radio.ini" "%CFG%\radio.ini" >nul
if not exist "%CFG%\youtube.txt" (
    copy /y "%PAYLOAD%\gta6-custom-radio\youtube.txt" "%CFG%\youtube.txt" >nul
    echo [ES] Creado youtube.txt de ejemplo.
    echo [EN] Example youtube.txt created.
) else (
    echo [ES] Conservo tu youtube.txt actual con tus playlists.
    echo [EN] Keeping your current youtube.txt with your playlists.
)
copy /y "%PAYLOAD%\gta6-custom-radio\TECLAS.txt" "%CFG%\TECLAS.txt" >nul

echo.
echo ============================================================
echo [ES] INSTALACION COMPLETA
echo [EN] INSTALL COMPLETE
echo.
echo [ES] 1. Abre:  "%CFG%\youtube.txt"
echo [ES]    y pon tus playlists:  Nombre=https://www.youtube.com/playlist?list=...
echo [EN] 1. Open:  "%CFG%\youtube.txt"
echo [EN]    and add your playlists:  Name=https://www.youtube.com/playlist?list=...
echo.
echo [ES] 2. Arranca VODKA, subete a un coche y elige "Custom" en la rueda.
echo [EN] 2. Start VODKA, get in a car and pick "Custom" on the radio wheel.
echo.
echo [ES] Teclas: END/HOME canciones - 9/0 volumen - P motor - ver TECLAS.txt
echo [EN] Keys:  END/HOME tracks   - 9/0 volume - P engine - see TECLAS.txt
echo ============================================================
pause
exit /b 0

:fail
echo.
echo [ES] Instalacion cancelada.
echo [EN] Installation cancelled.
pause
exit /b 1
