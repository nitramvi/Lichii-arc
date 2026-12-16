<!--
# SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
-->

<p align="center">
  <img src="dist/branding/lichii_icon_with_logo.png" alt="Lichii" width="420">
</p>

# Lichii-arc: Lichii for Intel Arc

**Lichii-arc** is a fork of the [Lichii](https://github.com/zortos293/eglantine) Nintendo Switch / Switch 2 emulator, tuned to run well on **Intel Arc GPUs on Windows**. It was built and tested on an **MSI Claw 8 AI+ (Core Ultra 7 258V, Arc 140V / Xe2, 32 GB)** handheld, playing on battery, with *The Legend of Zelda: Ocarina of Time* (Switch 2) as the main test game, plus *Breath of the Wild* and *Tears of the Kingdom* (Switch 1).

Created and maintained by **Pedro Martin ([nitramvi](https://github.com/nitramvi))**, developed together with Claude (Anthropic) as a coding assistant. Everything here builds on the work of the Lichii, Eden, yuzu and Sudachi developers and on fixes from several community forks (see [Credits](#credits)).

> [!IMPORTANT]
> This is an independent fork. It is **not** an official Lichii, Eden or yuzu release and is not affiliated with Nintendo. Games, keys and firmware are **not** included: only use games and system files you dumped yourself.

> [!NOTE]
> **Status (December 2026): paused.** Active work stopped on 15/12/2026 at **build-169**. The last build measured on hardware is **build-167/168**. Issues and pull requests are welcome, but answers may be slow.

---

## Who this is for

- Intel Arc integrated or discrete GPUs on **Windows** (Lunar Lake Arc 140V/130V, Meteor Lake Arc, Arc A/B-series). Tuned and measured on the Arc 140V; other Arc GPUs should benefit, but were not tested.
- Handhelds that run on battery (MSI Claw, etc.): the default preset aims at the best image the handheld can hold at a steady frame rate.
- Anyone hitting the classic Intel problems in Lichii: long freezes while shaders compile, drivers that take seconds per Switch 2 pipeline, black/red water, and slow loading every launch.

The goal, in order: **the image must look like the console or better**, then **no shader stutters, even the first time you enter a zone**, then speed.

## Results on the MSI Claw 8 AI+ (Arc 140V)

All numbers are from real play sessions on the Claw, Ocarina of Time in Kokiri Forest, on battery, Windows power mode "best performance", Intel driver 32.0.101.x, unless noted.

| What | Before | Lichii-arc |
|---|---|---|
| Shader freezes, Deku Tree / Navi scene, first run, empty cache | Lichii build-177: 58 frames over 100 ms, worst frame **20.6 s** (held draws waiting forever on the Intel compiler) | Native draws wait at most 50 ms per frame on Intel, then skip; shaders precompiled with pipeline libraries; no in-game freezes in the 14/12 trace |
| Ocarina of Time, Kokiri, frame rate | 22–24 fps, GPU 30–36 ms per frame (build-162/164 after the 09/12 upstream merge) | **27.5 fps, GPU 27.4 ms** (build-167, *consola* preset, GPU accuracy Low) |
| Game's own 1080p upscale compute pass | 5.01 ms | **3.71 ms** (XMX matrix path, transposed HMMA: 2 MMA instead of 4) |
| GPU submits per frame | 60 | **44** |
| Loading after the first run | ~90 s every launch (9 GB driver pipeline cache was never saved) | **12 s** |
| Closing the game | hang of ~20 s | **clean close in ~10 s** |
| Kokiri stream water | black / red (texture arrays in descriptor set 1 clashed with pipeline libraries) | **fixed in code** |
| *Breath of the Wild* (Switch 1), empty cache | Eden v0.2.1: light stutter; Eden Nightly: some stutter | very smooth, 2 short hitches (0.63 s and 0.23 s) |

The game caps itself at 30 fps; with a warm cache Kokiri has held a locked 30 fps for minutes at a time (GPU 25–28 ms), dropping to 24–28 fps in heavier spots.

## What Lichii-arc changes

Most changes sit behind `LICHII_*` / `EDEN_NX2_*` environment variables so they can be switched off one by one. `PRUEBA-vars.bat` turns on the ones that helped on the Claw.

**Shader compilation and stutter (Intel drivers are slow at Switch 2 pipelines)**
- Capped wait for held native draws on Intel Windows (`LICHII_NATIVE_HARD_WAIT_MS`, 50 ms), like yuzu's async shaders, instead of waiting without limit.
- Graphics pipeline libraries (`EDEN_NX2_GPL=1`) plus shader precache from the game files, zone prewarm, E-core compilation (`LICHII_ECORE_COMPILE`), and big driver pipeline cache that is saved after loading without rewriting 9 GB (`LICHII_BIG_PIPELINE_CACHE`).
- Asynchronous translation of new shaders on workers (`LICHII_ASYNC_TRANSLATE`) and related scheduling fixes ported from conongnang.

**GPU time per frame**
- XMX matrix units for HMMA (`LICHII_XMX_HMMA_T=1`), native fp16 on Intel Xe2 (`LICHII_INTEL_FP16=1`), hardware float atomic add.
- Fewer render pass breaks and barriers: upload reordering (`LICHII_UPLOAD_REORDER`), batched buffer copies (`LICHII_BUF_BATCH_PLAIN`), occlusion query copies that wait only for the last query (`LICHII_QUERY_WAIT_LAST`), batched occlusion flag copies (`LICHII_OCCL_FLAG`), image pool (`LICHII_IMAGE_POOL`), idle flush inside long render passes (`LICHII_IDLE_FLUSH_IN_PASS`).
- Texture work that is not repeated: skip re-uploads with identical bytes (`LICHII_TEX_SAME`), bind only the live entries of Ocarina's light table (`LICHII_HANDLE_TABLE_COUNT`), spread ASTC transcodes over frames (`LICHII_ASTC_DEFER`) with a RAM cache.

**Image**
- Upscaler presets for Ocarina of Time: the game's own scaling as on the console, FSR 4 on Intel through `fsr4-vk`, XeSS, FSR 3.1.
- Water fix with pipeline libraries, ASTC colour exactness, LOD bias for handheld.

**Windows / memory**
- Lets the page file grow before textures get trimmed for the whole session (`LICHII_COMMIT_GROW`).
- Releases the pipeline cache on close with a heartbeat, so closing does not hang.

The full log of every change, with what was measured and why, is in the release notes of [`prueba-claw`](https://github.com/nitramvi/Lichii-arc/releases/tag/prueba-claw) and in [`tools/lichii-arc/prueba/NOTAS.md`](tools/lichii-arc/prueba/NOTAS.md) (Spanish).

## Install and play (Windows)

1. Install an official Windows build of Lichii from [zortos293/eglantine releases](https://github.com/zortos293/eglantine/releases) in a folder of its own (for example `C:\Lichii-arc`), and set it up as usual: keys, firmware and your game folder. This gives you the Qt libraries the Lichii-arc exe needs.
2. From the [`prueba-claw` release](https://github.com/nitramvi/Lichii-arc/releases/tag/prueba-claw), download `lichii-prueba.exe`, `PRUEBA.bat` and `PRUEBA-vars.bat` into that same folder.
3. Copy [`tools/lichii-arc/claw/OoT-Lichii-Arc.bat`](tools/lichii-arc/claw/OoT-Lichii-Arc.bat) into the folder too: `PRUEBA.bat` takes its base settings from it.
4. Optional: [`tools/lichii-arc/claw/config/`](tools/lichii-arc/claw/config) has the Claw's settings (`qt-config.ini`, and the Ocarina of Time per-game profile). Copy them to `user\config\` and **change the paths inside** to your own folders.
5. Run **`PRUEBA.bat`**. Every time it opens it checks the release and downloads a newer `lichii-prueba.exe` and `PRUEBA-vars.bat` if there is one.

The first launch prepares all the game's shaders and can take a long time (tens of minutes for Ocarina of Time on an Arc 140V). Later launches load in about 12 s.

For Switch 1 games use `PRUEBA-switch1.bat` (downloaded by `PRUEBA-vars.bat`), or `PRUEBA-botw.bat` / `PRUEBA-totk.bat` from `tools/lichii-arc/claw/`.

### Presets

Set `LICHII_OOT_PRESET` before `PRUEBA.bat` runs (or edit `PRUEBA-vars.bat`):

| Preset | Rendering | Use |
|---|---|---|
| `consola` (default) | The game's own scaling, as on the Switch 2 | Best balance; the reference for all the numbers above |
| `calidad` | FSR 4: 1440x810 → 1080p | Nicest image, ~24–27 fps on battery |
| `xess` | XeSS: 1440x810 → 1080p | Compare speed with FSR 4 |
| `ahorro` | FSR 4: 960x540 → 1600x900, low-power mode | Only to save battery for a while; lowers image quality |

Other useful variables: `LICHII_OOT_GPU_ACC` (`normal` = Low, `high`), `LICHII_OOT_RES`, and every `LICHII_*` switch above (`0` turns it off). `PRUEBA-traza.bat` records a GPU trace in `user\log\`.

### Tips for Intel handhelds

- Check Windows' power mode before comparing frame rates: "best power efficiency" can cost ~25 % (the log prints `power_mode=`).
- If the screen stays black after waking from sleep, it is usually the driver or Panel Self Refresh, not the emulator: try another Intel driver and disable PSR in Intel Graphics Software.

## Building

Every push to the `prueba` branch that touches the source builds the Windows PGO binary in [`release-binaries.yml`](.github/workflows/release-binaries.yml) and replaces the `prueba-claw` release (`build-N` tags are kept as history). To build locally, follow the upstream [build guide](docs/Build.md).

## Credits

- **[Lichii](https://github.com/zortos293/eglantine)** by zortos293 and contributors (the repository was renamed from `zortos293/Lichii` to `zortos293/eglantine`): the emulator this fork is based on and merges from regularly (last merge: 13/12/2026, up to #3487).
- **Eden, yuzu and Sudachi** developers, on whose work Lichii is built.
- Forks and projects that changes were ported from (each port names its source commit in the notes):
  - [Eglantine](https://github.com/Eglantine-Community/Eglantine) (Eglantine Community): mask fold and other fixes.
  - [Fritchii](https://github.com/Frizti/Fritchii) by Frizti: occlusion flags, game list rescan fix, JIT rounding fix.
  - [conongnang/Lichii](https://github.com/conongnang/Lichii) by conongnang and kraibse: async translation, hot pages, guest writes, texture cache without GPU waits, scene trim, and more.
  - Orchid by MythosOfs (no longer public): reviewed for audio and dynarmic fixes.
  - [HeyListen](https://github.com/Sacrappy/HeyListen) by Sacrappy (and Longshot through it): light table count, commit growth, ASTC RAM cache ideas.
  - [NX2navi](https://github.com/tangerineturtle1/NX2navi): skipping identical texture uploads.
  - Open upstream PRs ported before they merged, such as #2652 (upload reorder, NoobOFN) and #1955 (image pool).
- yuzu Early Access 4176 for showing how async shaders avoid stutter on Intel.

## License

GPL-3.0-or-later, like Lichii. See [LICENSE.txt](LICENSE.txt) and [LICENSES/](LICENSES).

---

## Resumen en español

Lichii-arc es el fork de Lichii afinado para **GPUs Intel Arc en Windows**, hecho y probado por **Pedro Martin (nitramvi)** en una **MSI Claw 8 AI+ (Arc 140V)** a batería. En Ocarina of Time (Switch 2) pasa de congelones de hasta 20 s al compilar shaders a jugar sin tirones, de 22–24 fps a **27,5 fps** en Kokiri, de 90 s a **12 s** de carga, y arregla el agua negra. Para usarlo: instalá Lichii oficial, poné `lichii-prueba.exe`, `PRUEBA.bat` y `PRUEBA-vars.bat` del release `prueba-claw` y `OoT-Lichii-Arc.bat` en la misma carpeta, y abrí `PRUEBA.bat` (se actualiza solo). El proyecto está en pausa desde el 15/12/2026.
