<!--
# SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
-->

<p align="center">
  <img src="docs/arc/banner.svg" alt="Lichii-arc: Lichii, tuned for Intel Arc handhelds" width="100%">
</p>

<p align="center">
  <a href="https://github.com/nitramvi/Lichii-arc/releases/tag/prueba-claw"><img alt="Latest build" src="https://img.shields.io/badge/build-prueba--claw-00c7fd"></a>
  <img alt="GPU: Intel Arc" src="https://img.shields.io/badge/GPU-Intel%20Arc-0068b5">
  <img alt="Tested on MSI Claw 8 AI+" src="https://img.shields.io/badge/tested%20on-MSI%20Claw%208%20AI%2B-1c2a44">
  <img alt="Windows" src="https://img.shields.io/badge/platform-Windows-3b82f6">
  <a href="LICENSE.txt"><img alt="License: GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue"></a>
</p>

<p align="center">
  <a href="#install-and-play-windows"><b>Install</b></a> ·
  <a href="#results-on-the-msi-claw-8-ai-arc-140v"><b>Results</b></a> ·
  <a href="#what-lichii-arc-changes"><b>What changed</b></a> ·
  <a href="#presets"><b>Presets</b></a> ·
  <a href="#credits"><b>Credits</b></a> ·
  <a href="#resumen-en-español"><b>Español</b></a>
</p>

**Lichii-arc** is a fork of the [Lichii](https://github.com/zortos293/eglantine) Switch / Switch 2 emulator for people who play on **Intel Arc GPUs on Windows**, above all on handhelds running on battery. Made by **[nitramvi](https://github.com/nitramvi)** (Pedro Martin) on an MSI Claw 8 AI+, with Claude (Anthropic) as coding partner, on top of everything the Lichii, Eden, yuzu and Sudachi developers built.

> [!IMPORTANT]
> This is an independent fork, **not** an official Lichii, Eden or yuzu release, and not affiliated with Nintendo or Intel. Games, keys and firmware are **not** included: only use games and system files you dumped yourself.

> [!NOTE]
> **Status (December 2026):** active again. The fork follows Lichii's `nx2` branch; the numbers in "Where it stands today" are from build 188.

## Why this exists

I play on an **MSI Claw 8 AI+**: a Windows handheld with an Intel Core Ultra 7 258V and an **Arc 140V** GPU, usually on the couch and on battery. Lichii could already run *Ocarina of Time* (Switch 2) on it, but it wasn't really playable: every new area froze the game while the Intel driver compiled shaders (once for **20 seconds** in a single frame), the Kokiri river came out black, every start took a minute and a half, and closing the game hung.

The emulator's developers mostly test on NVIDIA, which is fair, so I started measuring on the Claw itself and fixing what the traces showed, one build at a time. Three rules, in this order:

1. **It has to look like the console, or better.** Options that lower quality are only for saving battery.
2. **No shader stutter**, not even the first time you walk into a new area. "Play it twice" is not a fix. This is the goal, and it is not fully met yet: see [where it stands today](#where-it-stands-today-build-188).
3. **Then speed.**

If you have an Intel GPU and Lichii feels rough, this is for you.

## Who this is for

- Intel Arc integrated or discrete GPUs on **Windows** (Lunar Lake Arc 140V/130V, Meteor Lake Arc, Arc A/B-series). Tuned and measured on the Arc 140V; other Arc GPUs should benefit too, but haven't been tested. Reports are very welcome.
- Handhelds that run on battery (MSI Claw and friends): the default preset aims at the best picture the handheld can hold at a steady frame rate.
- Anyone hitting the classic Intel problems in Lichii: long freezes while shaders compile, drivers that take seconds per Switch 2 pipeline, black or red water, and slow loading on every launch.

## Results on the MSI Claw 8 AI+ (Arc 140V)

### Where it stands today (build 188)

*Ocarina of Time* (Switch 2), `consola` preset, scene at 1440x810, no frame generation, MSI Center in AI mode, measured on 28 and 29 December 2026:

| Test | Result |
|---|---|
| Kokiri Forest, on battery | **26 fps** moving the camera, **24–26 fps** walking, with 4–6 frames over 100 ms while walking |
| Kokiri Forest, plugged in, 10 minutes straight | **18–20 fps**, held back by the power limit; 6 frames over 100 ms |
| Entering an area for the first time | freezes of **2.5 to 5 s** while new shaders compile |
| Entering it again | worst frame between 0.2 and 0.8 s |
| Memory, power and heat | 12–16 GB; about 28.5 W for the whole system on battery; up to 89–91 °C while loading, 79 °C playing |

So it is playable, but it is not a locked 30 fps. MSI's strongest mode, plugged in, runs faster but goes past 90 °C on this handheld, so I don't recommend it.

**Build 193 (30/12/2026), not tested on the Claw yet:** merges upstream up to #4275 and turns on tessellation in the shader warm-up (`LICHII_WARM_TESS=1`) plus a fast first build for any tessellated pipeline still missing (`LICHII_TESS_FALLBACK=1`). The first-visit freezes of 1.4–2.4 s in Kokiri Forest came from its tessellated terrain, which the warm-up skipped; this build should remove them, but the numbers above are still from build 188. The warm-up runs again once (about 40 minutes, plugged in).

**Next build (1/1/2027), not tested on the Claw yet:** merges upstream up to #4440, including its GPU split and buffer cache speedups (#4407, reported as +20–27 % in Ocarina of Time on an NVIDIA L4) and the CPU work in #4435. Upstream's cold-shader change (#4396) is left out: it skips draws while a shader builds, which is the one-frame flash this fork avoids, and it clashes with the fork's pipeline library warm-up.

### Before and after (builds 162–177)

These are earlier sessions, on battery with Windows on "best performance", so don't compare them directly with the table above.

<p align="center">
  <img src="docs/arc/results.svg" alt="Before and after on the MSI Claw 8 AI+: Kokiri Forest 22–24 fps to 27.5 fps; loading 90 s to 12 s; longest wait on held draws 20.6 s to a wait capped at 50 ms; the game's upscale pass 5.01 ms to 3.71 ms; closing ~20 s hang to ~10 s clean; GPU submits per frame 60 to 44" width="100%">
</p>

The game caps itself at 30 fps. *Breath of the Wild* (Switch 1) also plays very smoothly from an empty cache: two short hitches (0.63 s and 0.23 s) in a whole session, against light stutter on Eden v0.2.1 and some on Eden Nightly.

<details>
<summary><b>The full table, with how each number was taken</b></summary>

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

</details>

## What Lichii-arc changes

In short: shaders freeze the game far less, the GPU does less wasted work per frame, the picture stays as good as the console, and Windows stops getting in the way. Most changes sit behind `LICHII_*` / `EDEN_NX2_*` environment variables, so any of them can be switched off on its own.

<details>
<summary><b>Every change, grouped</b></summary>

`PRUEBA-vars.bat` turns on the ones that helped on the Claw.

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

</details>

## Install and play (Windows)

1. Install an official Windows build of Lichii from [zortos293/eglantine releases](https://github.com/zortos293/eglantine/releases) in a folder of its own (for example `C:\Lichii-arc`), and set it up as usual: keys, firmware and your game folder. This gives you the Qt libraries the Lichii-arc exe needs.
2. From the [`prueba-claw` release](https://github.com/nitramvi/Lichii-arc/releases/tag/prueba-claw), download `lichii-prueba.exe`, `PRUEBA.bat` and `PRUEBA-vars.bat` into that same folder.
3. Copy [`tools/lichii-arc/claw/OoT-Lichii-Arc.bat`](tools/lichii-arc/claw/OoT-Lichii-Arc.bat) into the folder too: `PRUEBA.bat` takes its base settings from it.
4. Optional: [`tools/lichii-arc/claw/config/`](tools/lichii-arc/claw/config) has the Claw's settings (`qt-config.ini`, and the Ocarina of Time per-game profile). Copy them to `user\config\` and **change the paths inside** to your own folders.
5. Run **`PRUEBA.bat`**. Every time it opens it checks the release and downloads a newer `lichii-prueba.exe` and `PRUEBA-vars.bat` if there is one.

The first launch prepares all the game's shaders and takes a long time: about 45 minutes for Ocarina of Time on an Arc 140V, so do it plugged in. Later launches load in about 12 s.

For Switch 1 games use `PRUEBA-switch1.bat` (downloaded by `PRUEBA-vars.bat`), or `PRUEBA-botw.bat` / `PRUEBA-totk.bat` from `tools/lichii-arc/claw/`.

### Presets

Set `LICHII_OOT_PRESET` before `PRUEBA.bat` runs (or edit `PRUEBA-vars.bat`):

| Preset | Rendering | Use |
|---|---|---|
| `consola` (default) | The game's own scaling, as on the Switch 2 | Best balance; the reference for the Ocarina of Time numbers above |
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

- **[Lichii](https://github.com/zortos293/eglantine)** by zortos293 and contributors (the repository was renamed from `zortos293/Lichii` to `zortos293/eglantine`): the emulator this fork is based on and merges from regularly (last merge: 1/1/2027, up to #4440, without #4396).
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
- The banner and charts in [`docs/arc/`](docs/arc) are drawn for this fork (plain SVG, no game art). Lichii's own logo and artwork in `dist/branding` are by YOB (yobslab).

**Sister project:** [HeyListen for Intel Arc](https://github.com/nitramvi/HeyListen), the same idea applied to the native *Ocarina of Time* recomp.

## License

GPL-3.0-or-later, like Lichii. See [LICENSE.txt](LICENSE.txt) and [LICENSES/](LICENSES).

---

## Resumen en español

Lichii-arc nació porque en la **MSI Claw 8 AI+ (Arc 140V)** Lichii andaba, pero no se podía jugar tranquilo: congelones de hasta 20 s cada vez que se compilaban shaders, el agua de Kokiri negra, 90 s de carga en cada arranque y un cierre que se colgaba. Lo hizo **nitramvi (Pedro Martin)**, midiendo todo en la Claw a batería, con Claude como ayudante de código y sobre el trabajo de Lichii, Eden, yuzu y Sudachi.

Hoy (build 188), *Ocarina of Time* (Switch 2) anda en Kokiri a **24–26 fps** a batería en modo IA, y a 18–20 fps enchufada en el mismo modo durante 10 minutos, por el límite de potencia. La primera vez que entrás a una zona todavía puede haber trabas de 2,5 a 5 segundos; después, el peor cuadro queda entre 0,2 y 0,8 s. El agua se ve bien, la carga bajó de 90 s a **12 s** y el juego cierra sin colgarse. La regla: primero que se vea como en la consola o mejor, después cero tirones, y recién después velocidad.

Para usarlo: instalá Lichii oficial, poné `lichii-prueba.exe`, `PRUEBA.bat` y `PRUEBA-vars.bat` del release `prueba-claw` y `OoT-Lichii-Arc.bat` en la misma carpeta, y abrí `PRUEBA.bat` (se actualiza solo). El primer arranque prepara los shaders y tarda unos 45 minutos: hacelo enchufado.
