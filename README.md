# YT Playlist Radio — VODKA edition

Puente de compatibilidad para usar **YT Playlist Radio** en **VODKA Launcher**.
Compatibility bridge to run **YT Playlist Radio** on **VODKA Launcher**.

- Versión / Version: **1.0.0**
- Juego / Game build: **1794606036** (GTA VI 1.0.2.1)
- Cargador / Loader: **ViceHook 0.3.2** (`vodka.exe`)
- Plataforma / Platform: Windows x64

[Español](#español) · [English](#english)

---

## Español

### Qué es

El mod original **YT Playlist Radio** es un plugin de **VISE**: su `.asi` exporta
`vise_plugin_init` y espera que el cargador le pase una tabla de host (ABI 1.1). **ViceHook**, el
cargador de VODKA, funciona al estilo ScriptHookV: carga el `.asi` y espera que el propio plugin se
registre con `scriptRegister`. Nunca llama a `vise_plugin_init`, así que el mod carga pero no hace
nada.

Este repositorio contiene un **host de compatibilidad** (`gta6-custom-radio.asi`, unos 280 KB) que
implementa el contrato de VISE sobre ViceHook y ejecuta el plugin original **sin modificarlo**:

- registra un tick con `scriptRegister` + `scriptWait(0)`;
- ofrece `log`, ticks, capacidades y despacho de nativos con la **aridad de retorno** correcta
  (imprescindible: sin ella todos los nativos devolvían 0 y el mod creía que el juego estaba en pausa);
- carga el plugin original como `gta6-custom-radio-core.dll` desde `mods\`;
- calcula la carpeta de datos `mods\gta6-custom-radio\`;
- protege los ticks con SEH y apaga el core limpiamente al cerrar el juego.

### Autoría y créditos

- **Adaptación a VODKA, host de compatibilidad y funciones extra:** **cizana9804**, con ayuda de
  **DeepSeek** (asistente de IA) para el análisis del binario, el host VISE→ViceHook y este
  repositorio.
- **Mod original YT Playlist Radio 1.1.0:** **mastersword64** (**GTA6-FM**), adaptado a su vez de
  **GTA6 Custom Radio** de **kunaiss**, y empaquetado como YT Playlist Radio por **dkznnsx**.
- **VISE (VI Script Extender):** letilav0 — define la ABI que el plugin original espera.
- **ViceHook / Kerosene:** ACDevkit — el cargador y el ecosistema de VODKA.

El plugin original y los assets del mod **no se redistribuyen aquí**: los descarga el usuario desde
su autor. Este repositorio solo publica **nuestro código** y los archivos de configuración.

### Qué resuelve

| Problema | Solución |
| --- | --- |
| VISE ABI 1.1 vs ViceHook (ScriptHookV) | Host de compatibilidad que implementa `vise_host_api_v1` sobre ViceHook. |
| El plugin retornaba tras el primer tick | Bucle `scriptWait(0)` como exige ViceHook/ScriptHookV. |
| Nativos a cero (`game paused, timer 0`) | Tabla de aridad de retorno (`natives_ret.inc`) y `return_count` correcto. |
| La música se cortaba al bajarte del coche | `SET_VEHICLE_KEEP_ENGINE_ON_WHEN_ABANDONED` + `SET_VEHICLE_ENGINE_ON` tras salir. |
| Sin control manual del motor | Tecla **P** (configurable) para encender/apagar el motor. |
| Volumen solo de Custom | Teclas **9/0** contextuales: Custom o radio del vehículo según lo que suene. |

### Funciones de esta versión

- **Compatibilidad total con VODKA Launcher** (`vodka.exe`): traducción de ticks y de nativos.
- **La música y todas las emisoras siguen sonando fuera del vehículo** al bajarte (el motor queda
  encendido y la radio continúa; `play_outside_car` del original).
- **Encendido y apagado manual del motor/vehículo con la tecla P** (a menos de 30 m del coche).
- **Control rápido de volumen con 9 y 0**: 9 sube, 0 baja; actúan sobre Custom si está sonando o
  sobre la radio del coche si no (configurable en `radio.ini`).
- **Teclas rebindeables** por cualquier usuario desde `radio.ini` (ver `TECLAS.txt`).
- **Instalador automático** con respaldo del `.asi` original.
- **Logs detallados** en `gta6-custom-radio-vodka.log` para diagnosticar cualquier fallo.

### Requisitos

1. Windows x64 con **VODKA Launcher** (`vodka.exe`, ViceHook 0.3.2, build 1794606036).
2. El mod original **YT Playlist Radio 1.1.0** (solo el `.asi`): se descarga desde
   <https://github.com/dkznnsx/yt-playlist-radio/releases>.
3. Conexión a Internet la primera vez (el mod descarga `yt-dlp`, `deno` y `ffmpeg`, ~150 MB).

### Instalación paso a paso

1. **Descarga el mod original** YT Playlist Radio 1.1.0 y descomprímelo.
2. Copia su archivo `plugins\gta6-custom-radio.asi` a la carpeta del juego:
   `...\vodka-win64\mods\gta6-custom-radio.asi`.
   (Opcional: copia también `plugins\gta6-custom-radio\` a `mods\gta6-custom-radio\`; el instalador
   respeta tu `youtube.txt` y respalda el `radio.ini`.)
3. **Descarga este release** (`yt-playlist-radio-vodka-v1.0.0.zip`) y descomprímelo **en una carpeta
   aparte** (no dentro de la carpeta del juego).
4. Ejecuta **`instalar-en-vodka.bat`** y arrastra la carpeta `vodka-win64` (la que contiene
   `vodka.exe`) cuando te la pida.
   El instalador:
   - comprueba que el `.asi` original está en `mods\`;
   - crea `gta6-custom-radio.asi.original.bak` y `gta6-custom-radio-core.dll`;
   - copia nuestro `gta6-custom-radio.asi`;
   - crea `mods\gta6-custom-radio\` con `radio.ini`, `youtube.txt` de ejemplo y `TECLAS.txt`.
5. Abre `...\vodka-win64\mods\gta6-custom-radio\youtube.txt` y pon tus playlists, una por línea:

   ```text
   Mi Lista=https://www.youtube.com/playlist?list=XXXXXXXXXXXX
   Otra Lista=https://music.youtube.com/playlist?list=YYYYYYYYYYYY
   ```

   Usa enlaces de **lista** (`/playlist?list=`), públicas o no listadas.
6. Arranca VODKA, entra al modo historia, súbete a un coche y elige **Custom** en la rueda de radio.
   La primera vez descargará las herramientas (~150 MB).

### Teclas por defecto

| Acción | Tecla |
| --- | --- |
| Siguiente / anterior canción | `END` / `HOME` |
| Subir / bajar volumen (contextual) | `9` / `0` |
| Encender / apagar motor | `P` |
| Cambiar de fuente | `PGDN` / `PGUP` |

Todo se puede cambiar en `radio.ini`; la guía completa está en
[`release/mods/gta6-custom-radio/TECLAS.txt`](release/mods/gta6-custom-radio/TECLAS.txt).

### Compilar desde el código

Requisitos: **Visual Studio 2019, 2022 o 2026** con la carga de trabajo
“Desarrollo para el escritorio con C++” (MSVC x64).

```bat
build.bat
```

Genera `build\gta6-custom-radio.asi`. Después:

1. renombra el `.asi` original de `mods\` a `gta6-custom-radio-core.dll`;
2. copia `build\gta6-custom-radio.asi` a `mods\`.

Código en [`src/`](src/):

| Archivo | Contenido |
| --- | --- |
| `shim.cpp` | Host VISE→ViceHook, ticks, rutas, motor, volumen, hooks de salida. |
| `host_impl.cpp/.h` | Implementación de `vise_host_api_v1` (log, ticks, capacidades, nativos). |
| `vise_abi.h` | ABI pública de VISE 1.1 (layout exacto). |
| `natives_ret.inc` | Tabla hash→slots de retorno, generada de la tabla de nativos de ViceHook. |

### Windows Defender y falsos positivos

Un `.asi` que hace **hooks en memoria** (parchea la IAT de `GetAsyncKeyState`, lee/escribe estado del
juego) puede activar heurísticas genéricas de Windows Defender aunque no sea malicioso. Por eso:

- **todo el código fuente está en [`src/`](src/)** para que cualquiera lo audite;
- si confías en el código, añade una **exclusión** para la carpeta del juego en Defender;
- **no desactives Defender globalmente**;
- si te sale una detección, repórtala como falso positivo a Microsoft indicando el repositorio.

### Qué NO incluye este repositorio

- El binario original **`gta6-custom-radio-core.dll`** (es del autor del mod; lo descargas tú).
- Las herramientas de descarga (`yt-dlp.exe`, `deno.exe`, `ffmpeg.exe`) ni la caché.
- Archivos del juego o del launcher.
- El logo original del mod.

### Licencia

El código de este repositorio (host, instalador y documentación) se publica bajo **MIT** — ver
[`LICENSE`](LICENSE). El mod original, sus assets y las herramientas de terceros mantienen sus
propias licencias y **no** están cubiertos por esta MIT.

---

## English

### What this is

The original **YT Playlist Radio** mod is a **VISE** plugin: its `.asi` exports `vise_plugin_init`
and expects the loader to pass a host table (ABI 1.1). **ViceHook**, VODKA's loader, works the
ScriptHookV way: it loads the `.asi` and waits for the plugin to register itself with
`scriptRegister`. It never calls `vise_plugin_init`, so the mod loads but does nothing.

This repository ships a **compatibility host** (`gta6-custom-radio.asi`, ~280 KB) that implements the
VISE contract on top of ViceHook and runs the original plugin **unmodified**:

- registers a tick with `scriptRegister` + `scriptWait(0)`;
- provides `log`, ticks, capabilities and native dispatch with the correct **return arity** (without
  it every native returned 0 and the mod thought the game was paused);
- loads the original plugin as `gta6-custom-radio-core.dll` from `mods\`;
- resolves its data folder `mods\gta6-custom-radio\`;
- guards ticks with SEH and shuts the core down cleanly when the game exits.

### Credits

- **VODKA adaptation, compatibility host and extra features:** **cizana9804**, with help from
  **DeepSeek** (AI assistant) for binary analysis, the VISE→ViceHook host and this repository.
- **Original YT Playlist Radio 1.1.0:** **mastersword64** (**GTA6-FM**), adapted from **GTA6 Custom
  Radio** by **kunaiss**, and packaged as YT Playlist Radio by **dkznnsx**.
- **VISE (VI Script Extender):** letilav0 — defines the ABI the original plugin expects.
- **ViceHook / Kerosene:** ACDevkit — the loader and the VODKA ecosystem.

The original plugin and its assets are **not redistributed here**: users download them from the
original author. This repository only publishes **our code** and configuration files.

### What it fixes

| Problem | Fix |
| --- | --- |
| VISE ABI 1.1 vs ViceHook (ScriptHookV) | Compatibility host implementing `vise_host_api_v1` over ViceHook. |
| The plugin returned after the first tick | `scriptWait(0)` loop as ViceHook/ScriptHookV requires. |
| Natives returned 0 (`game paused, timer 0`) | Return-arity table (`natives_ret.inc`) and correct `return_count`. |
| Music stopped when getting out of the car | `SET_VEHICLE_KEEP_ENGINE_ON_WHEN_ABANDONED` + `SET_VEHICLE_ENGINE_ON` after exit. |
| No manual engine control | **P** key (configurable) to turn the engine on/off. |
| Volume only for Custom | Contextual **9/0** keys: Custom or the vehicle radio, whichever is playing. |

### Features

- **Full VODKA Launcher compatibility** (`vodka.exe`): native and tick translation.
- **Music and every station keep playing outside the vehicle** when you get out (engine stays on).
- **Manual engine on/off with P** (within 30 m of the car).
- **Quick volume with 9 and 0**: 9 up, 0 down; Custom if it is playing, the vehicle radio otherwise.
- **User-rebindable keys** through `radio.ini` (see `TECLAS.txt`).
- **Automatic installer** that backs up the original `.asi`.
- **Detailed logs** in `gta6-custom-radio-vodka.log`.

### Requirements

1. Windows x64 with **VODKA Launcher** (`vodka.exe`, ViceHook 0.3.2, build 1794606036).
2. The original **YT Playlist Radio 1.1.0** `.asi` from
   <https://github.com/dkznnsx/yt-playlist-radio/releases>.
3. Internet the first time (the mod downloads `yt-dlp`, `deno` and `ffmpeg`, ~150 MB).

### Install step by step

1. **Download the original mod** YT Playlist Radio 1.1.0 and extract it.
2. Copy its `plugins\gta6-custom-radio.asi` to `...\vodka-win64\mods\gta6-custom-radio.asi`.
3. **Download this release** (`yt-playlist-radio-vodka-v1.0.0.zip`) and extract it **to a separate
   folder** (not inside the game folder).
4. Run **`instalar-en-vodka.bat`** and drag the `vodka-win64` folder (the one with `vodka.exe`).
   The installer checks the original `.asi`, creates `gta6-custom-radio.asi.original.bak` and
   `gta6-custom-radio-core.dll`, copies our bridge and creates the config folder (keeping your
   `youtube.txt`).
5. Edit `...\vodka-win64\mods\gta6-custom-radio\youtube.txt` and add your playlists, one per line:

   ```text
   My List=https://www.youtube.com/playlist?list=XXXXXXXXXXXX
   Another List=https://music.youtube.com/playlist?list=YYYYYYYYYYYY
   ```

   Use **playlist** links (`/playlist?list=`), public or unlisted.
6. Start VODKA, enter Story Mode, get in a car and pick **Custom** on the radio wheel. The first
   launch downloads the tools (~150 MB).

### Default keys

| Action | Key |
| --- | --- |
| Next / previous track | `END` / `HOME` |
| Volume up / down (contextual) | `9` / `0` |
| Engine on / off | `P` |
| Change source | `PGDN` / `PGUP` |

Everything can be changed in `radio.ini`; full guide in
[`release/mods/gta6-custom-radio/TECLAS.txt`](release/mods/gta6-custom-radio/TECLAS.txt).

### Build from source

Requirements: **Visual Studio 2019, 2022 or 2026** with the “Desktop development with C++” workload
(MSVC x64).

```bat
build.bat
```

It produces `build\gta6-custom-radio.asi`. Then rename the original `mods\gta6-custom-radio.asi` to
`gta6-custom-radio-core.dll` and copy our bridge into `mods\`.

Source in [`src/`](src/): `shim.cpp` (host, ticks, paths, engine, volume, exit hooks),
`host_impl.cpp/.h` (the `vise_host_api_v1` implementation), `vise_abi.h` (exact ABI 1.1 layout) and
`natives_ret.inc` (hash→return-slots table generated from ViceHook's native table).

### Windows Defender and false positives

An `.asi` that does **in-memory hooks** (patches the `GetAsyncKeyState` IAT, reads/writes game state)
can trigger generic heuristics even when it is harmless. Therefore:

- **all source code is in [`src/`](src/)** for anyone to audit;
- if you trust the code, add an **exclusion** for the game folder in Defender;
- **do not disable Defender globally**;
- report detections to Microsoft as false positives, pointing to this repository.

### What this repository does NOT include

- The original **`gta6-custom-radio-core.dll`** binary (it belongs to the original author).
- The download tools (`yt-dlp.exe`, `deno.exe`, `ffmpeg.exe`) or the cache.
- Game or launcher files.
- The original mod logo.

### License

This repository's code (host, installer and docs) is released under **MIT** — see [`LICENSE`](LICENSE).
The original mod, its assets and third-party tools keep their own licenses and are **not** covered by
this MIT license.
