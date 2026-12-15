@echo off
rem PRINCIPAL (17/11): precision alta + diagnostico + video del menu a 60 + texturas mas detalladas en portatil.
rem La version anterior quedo como OoT-Lichii-Arc-anterior.bat
cd /d "%~dp0"
rem OoT - LICHII-ARC DEFINITIVO: receta + piezas (GPL) + XeSS + mascara por profundidad + afilado + todas las mejoras Receta + piezas (GPL) + XeSS + mascara + todas las mejoras nuevas
rem La primera vez arma el precache del juego y compila las piezas en la pantalla de carga. No toques Skip.
rem Nunca saltea dibujos (sin fantasmas): native_async_draws=0.
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^oot_anti_aliasing\\default=.*','oot_anti_aliasing\default=true' -replace '^oot_anti_aliasing=.*','oot_anti_aliasing=0' -replace '^fsr_sharpening_slider\\default=.*','fsr_sharpening_slider\default=false' -replace '^fsr_sharpening_slider=.*','fsr_sharpening_slider=50' -replace '^anti_aliasing\\default=.*','anti_aliasing\default=false' -replace '^anti_aliasing=.*','anti_aliasing=0' -replace '^fullscreen\\default=.*','fullscreen\default=false' -replace '^fullscreen=.*','fullscreen=true' -replace '^fullscreen_mode\\default=.*','fullscreen_mode\default=false' -replace '^fullscreen_mode=.*','fullscreen_mode=1' -replace '^aspect_ratio\\default=.*','aspect_ratio\default=false' -replace '^aspect_ratio=.*','aspect_ratio=3' -replace '^fps_limit\\default=.*','fps_limit\default=false' -replace '^fps_limit=.*','fps_limit=30' -replace '^frame_gen\\default=.*','frame_gen\default=true' -replace '^frame_gen=.*','frame_gen=false' -replace '^check_for_updates\\default=.*','check_for_updates\default=false' -replace '^check_for_updates=.*','check_for_updates=false' -replace '^native_async_draws\\default=.*','native_async_draws\default=false' -replace '^native_async_draws=.*','native_async_draws=0' -replace '^use_graphics_pipeline_library\\default=.*','use_graphics_pipeline_library\default=false' -replace '^use_graphics_pipeline_library=.*','use_graphics_pipeline_library=true' -replace '^precache_shaders\\default=.*','precache_shaders\default=false' -replace '^precache_shaders=.*','precache_shaders=2' -replace '^scaling_filter\\default=.*','scaling_filter\default=false' -replace '^scaling_filter=.*','scaling_filter=6' -replace '^use_docked_mode\\default=.*','use_docked_mode\default=false' -replace '^use_docked_mode=.*','use_docked_mode=0' -replace '^gpu_accuracy\\default=.*','gpu_accuracy\default=false' -replace '^gpu_accuracy=.*','gpu_accuracy=1' | Set-Content $f"
set LICHII_INTEL_VIDS=1
set LICHII_PRECOMPILED_ANY_BUILD=1
rem Red de seguridad: lo que la receta no tiene se arma por piezas (milisegundos)
set EDEN_NX2_GPL=1
rem Un shader nuevo se usa primero sin optimizar (rapido) y el optimizado lo reemplaza despues
rem EDEN_NX2_FAST_FIRST apagado: los compute ya estan en la cache del driver por el precache
rem Funciones compartidas como llamadas: el driver compila mucho mas rapido
set EDEN_NX2_COMPUTE_NOINLINE=1
set EDEN_NX2_GRAPHICS_NOINLINE=1
set LICHII_OOT_RENDER_SCALE=performance
set LICHII_OOT_HANDHELD_LOD_BIAS=-0.5
set LICHII_OOT_FSR_1440=1
set EDEN_NX2_DLSS_REPLACEMENT=xess
set LICHII_OOT_AUTO_MASK=1
set LICHII_OOT_AUTO_MASK_MODE=3
set LICHII_OOT_AUTO_MASK_THRESHOLD=0.04
set LICHII_OOT_JITTER_SCALE=0.5
set EDEN_NX2_FRAMES_AHEAD=0
set EDEN_NX2_STUTTER_TRACE=1
rem --- Nuevo: congelones de shaders ---
set LICHII_WARM_TESS=1
set LICHII_SMART_FAST=1
set LICHII_TESS_FALLBACK=1
set LICHII_ZONE_PREWARM=1
set LICHII_SHADER_PROVENANCE=1
rem --- Nuevo: nucleos, cache del driver, memoria, texturas ---
set LICHII_ECORE_COMPILE=1
set LICHII_BIG_PIPELINE_CACHE=1
set LICHII_MEM_PREWARM=1
rem LICHII_ASTC_DISK_CACHE apagado: leer del disco tardaba mas que convertir
rem --- Nuevo: XeSS sin congelar al entrar ---
set LICHII_XESS_EARLY_INIT=1
rem --- Diagnostico: F9 o L3+R3 marca el momento y guarda captura ---
set LICHII_DIAG=1
set LICHII_WARM_COMPUTE_SKIPPED=1
rem --- Nuevo: video del menu a su velocidad (60 fps solo sin escena 3D; jugando sigue en 30) ---
set LICHII_MENU_FPS=60
rem XeSS reinicio por camara rapida APAGADO: se disparaba caminando y no cambiaba el brillo
set LICHII_XESS_FAST_RESET=0
rem Generacion de frames apagada (la usa solo el bat de 60 fps)
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^frame_gen\\default=.*','frame_gen\default=false' -replace '^frame_gen=.*','frame_gen=false' | Set-Content $f"
start "" lichii-menu3.exe
