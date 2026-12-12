# Third-party notices

This repository contains only original code written for the VODKA adaptation plus one
generated data table. It does **not** contain the original YT Playlist Radio plugin, game
files, or third-party binaries.

## natives_ret.inc

`src/natives_ret.inc` is a `native hash -> number of 64-bit return slots` table generated
from the native table embedded in **ViceHook.dll** (ACDevkit, MIT), which follows the public
GTA VI `1.0.2.1` native catalog (`ragetools/vi-natives`). It contains API names, hashes and
return-arity metadata only — no game code, assets or binaries.

## Runtime downloads

At runtime the original plugin may download `yt-dlp`, `deno` and `ffmpeg` from their official
sources. Those tools are not part of this repository and keep their own licenses.

## Original mod

**YT Playlist Radio** by mastersword64 (GTA6-FM), based on GTA6 Custom Radio by kunaiss, and
packaged by dkznnsx. It is not redistributed here; users obtain it from its author.

## Frameworks

- **VISE (VI Script Extender)** — letilav0 (MIT): defines the plugin ABI this host implements.
- **ViceHook / Kerosene** — ACDevkit (MIT): the VODKA loader/ecosystem.
