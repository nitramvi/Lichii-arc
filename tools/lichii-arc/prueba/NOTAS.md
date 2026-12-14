# Prueba Claw (rama `prueba`)

Una sola rama y un solo release (`prueba-claw`). En la Claw: `PRUEBA.bat` + `lichii-prueba.exe`; el bat baja solo cada versión nueva.

## Esta versión (11/12): 77 mejoras nuevas de Lichii + fp16

**Merge de zortos293/Lichii `nx2` hasta #3388 (77 commits desde #3315).** Lo que más importa acá: TotK y BotW Switch 2 Edition leen bien las texturas con orden GOB (#3342, reemplaza nuestro arreglo de TotK), arreglos de Metroid Prime 4 NS2, clears enmascarados que escribían profundidad 0 (#3318), ATOM/RED INC/DEC, un storage view por tipo de textura, válvula de drenaje del puller (e08c0b31), FSR 3.1 con escalado dinámico, FlyHigh v0.15.3, nuevas instrucciones Ampere en el traductor de shaders. El workflow de CI queda el nuestro (el de upstream cambió PGO/caché y publicaría otro release). Sigue `LICHII_INTEL_FP16=1` del build anterior.

No traído de los forks (11/12): Eglantine c8fa293 (guardar la caché de pipelines sin borrar la anterior si falla: lo nuestro ya escribe a .tmp y renombra), a12a603 (ScratchBuffer al leer NUP: su código de NUP es otro y la ganancia es chica), 5a15a70/a544924 (lowering Maxwell para vertex shaders de MK World: cambio de Eglantine para NVIDIA), 7f0c98b y e78eb3c (build de Android y MinGW), 157492d (benchmarks de MK World), 335ce79/3c7cf42 (versión y changelog). Orchid (MythosOfs/orchid): el repo ya no es público. conongnang y Fritchii: sin commits desde el 09/12.

Qué probar: PRUEBA.bat (consola) en Kokiri ~3 minutos: fps contra 25,5, y si fp16 rompe algo (`LICHII_INTEL_FP16=0`). La primera vez vuelve a preparar shaders.

## Esta versión (10/12, tarde): fp16 en Intel

La traza con consola (10/12) muestra 38 ms de GPU por cuadro: dibujos ~17 ms, compute ~11 ms (un compute del juego a 1080p, `e40f5efb`, se lleva ~5 ms solo) y ~14 ms con la GPU parada esperando envíos. El emulador apagaba fp16 en todas las Intel con Windows por un crash viejo de Astral Chain; la Arc 140V (Xe2) hace fp16 al doble que fp32 y los shaders de Switch 2 usan mucho HFMA2. Nuevo `LICHII_INTEL_FP16=1` (prendido en PRUEBA-vars, ítem 50) lo deja prendido. Cambia el SPIR-V: la primera vez vuelve a preparar los shaders (puede tardar).
Qué probar: PRUEBA.bat en Kokiri ~3 minutos (fps contra 25,5 de consola), y que no haya cosas rotas ni cierres.

## Esta versión (10/12, noche): agua arreglada en el código + menos copias de las occlusion flags

- **Agua negra/roja de Kokiri:** la causa era que desde el merge del 09/12 Lichii pone los arrays grandes de texturas en el set 1, y con nuestras bibliotecas de pipelines (GPL) cada etapa tiene su propio set (el 1 es el del vertex shader): el agua leía otros descriptores. Ahora con GPL los arrays quedan en el set 0, como antes (lo mismo que hacía `EDEN_NX2_NO_SEPARATE_ARRAYS=1`, que se probó el 10/12 y devolvió el agua).
- **`LICHII_OCCL_FLAG`:** la traza del 10/12 mostraba ~1.000 copias chicas por cuadro de las flags al espejo y ~450 copias de flags con una barrera cada una (~1,9 ms de GPU). Ahora se juntan: una copia por tramo de cada banco y una sola barrera.
- Qué probar: PRUEBA-novedades.bat en Kokiri ~3 minutos: agua bien y fps (la última sin traza: ~22 fps, GPU ~32 ms).

## Esta versión (10/12): arreglo del agua negra

En la prueba del 09/12 (build-162) el agua del arroyo de Kokiri salía negra; apagar `LICHII_OCCL_FLAG` e `LICHII_IMAGE_POOL` no la arreglaba (y sin OCCL_FLAG el bosque se veía demasiado brillante), así que las dos vuelven a 1. Se traen de Lichii los 4 arreglos posteriores al merge: #3293 y #3294 (las lecturas del hilo de atrás esperan a las escrituras de payload que quedaron pendientes en GPURender: en DK Bananza dejaban la escena en negro), #3300 (las trampas de lectura no se pierden al descachear una página) y #3315 (repack de vértices sin carrera: geometría negra que titila). Mismo bat: `PRUEBA-novedades.bat`, Kokiri ~3 minutos, mirar el agua.

## Esta versión (09/12): 263 mejoras nuevas de Lichii

**Merge de zortos293/Lichii `nx2` hasta el 09/12 (263 commits desde #2743) con todo lo nuestro.** Bat nuevo: `PRUEBA-novedades.bat` (preset calidad; lo baja `PRUEBA-vars.bat` la primera vez). Comparar en Kokiri, ~3 minutos.

Lo de Lichii reemplaza nuestras versiones donde ahora hace lo mismo:
- caché de traducción de direcciones de GPU (reemplaza `LICHII_TRANSLATION_CACHE`);
- pool de imágenes genérico (`LICHII_IMAGE_POOL` sigue siendo el interruptor);
- copias de consultas que esperan solo la última en Intel Windows (lo que hacía `LICHII_QUERY_WAIT_LAST`);
- staging compartido y VMA con locks siempre (`LICHII_STAGING_LOCK`, `LICHII_VMA_LOCKS`);
- texturas con orden GOB de Maxwell para TotK/Xenoblade Switch 2 Edition (#3269, #3272, #2807);
- nuevo camino de transcodificación ASTC; la parte de GPU de `LICHII_TEXDECODE_EXACT`, `LICHII_ASTC_DISK_CACHE` y la medición de `LICHII_ASTC_DEFER_US` ya no se enganchan ahí (las dos últimas estaban apagadas);
- write-backs del texture cache en tanda (se conservan el recorte de escena y las notas de thrash);
- lista de juegos Spotlight (el port de SwapEntries de Fritchii queda obsoleto).

Se conservan: XMX HMMA, GPL (las etapas de librería no separan arrays de texturas), SMART_FAST, SPLIT_OWNER, GUEST_FAST, MENU_FPS, MOVIE_NO_FOLLOW, OOT_TEX_GAP, DIAG, UPLOAD_COALESCE, WFI_DEFER (no cuando se sincronizaron consultas), LOW_POWER, BIG_PIPELINE_CACHE, precache de shaders y recetas, orden DMA de TotK NS2E, tamaño de índices de Switch 2. `LICHII_OCCL_FLAG` rehecho sobre la nueva sincronización de consultas de Lichii. El pase de disponibilidad para AMD ya no se usa.

No traído de los forks (09/12): Orchid (base Eglantine/Eden, no Lichii): monitor exclusivo de dynarmic por línea de caché (73b6ed2f, 3 conflictos: corrida aparte), barrera del dispatch (f605e370, neutro en su medición y el código de Lichii es otro), blits 3D por rebanada (87af602b, cd612d22: Lichii ya tiene `CopyVolumeSlice`), punteros de pipelines desalojadas (834f22f6, 8 conflictos), HostTiming al cerrar (a1de9b0c), ampere TotK cavernas (8c5acc92, frontend de Orchid), LEA (12fa43f4), RADV y AMD (0a5923f0, fa305a9d), NUP codec 3 y AM/bcat (herramientas de Orchid). conongnang, Fritchii y Eglantine: sin commits nuevos desde el 04/12.

Qué probar: OoT en Kokiri ~3 minutos con `PRUEBA-novedades.bat` (fps, tirones al entrar a zonas, consultas/lens flare con `LICHII_OCCL_FLAG`). Si aparece algo raro en luces/objetos que titilan: `LICHII_OCCL_FLAG=0`.

## Esta versión (28/11, tarde)

**Objetivo: menos cortes de render pass en la GPU, menos trabajo al crear imágenes y menos texturas recortadas por falta de memoria (todos los juegos, OoT en especial).** Sigue todo lo de la versión anterior (ítem 30, TEX_SAME, HANDLE_TABLE_COUNT, ASTC_DEFER, preset calidad, LSFG x2).

Nuevo (apagado salvo en PRUEBA-vars.bat, ítem 31):
- `LICHII_IMAGE_POOL=1` (port del PR abierto de upstream [zortos293/Lichii#1955](https://github.com/zortos293/Lichii/pull/1955), `EDEN_NX2_IMAGE_POOL`): las imágenes que el recolector de texturas borra (cuando la GPU ya terminó con ellas) quedan hasta 5 s en un pool; una imagen nueva con la misma forma toma una de ahí en vez de crear otra y pedir memoria. OoT pone los render targets de cada cuadro en posiciones que cambian: al mover la cámara crea y borra ~80 por segundo con pocas formas. El pool se achica solo (tope entre 64 MiB y 1 GiB según el margen) y se vacía si falta memoria. Con `LICHII_IMAGE_REAPER=1` la imagen va al pool en vez de al hilo que destruye. Log cada 10 s: `image pool 10.0s (per s): taken …, made new …`.
- `LICHII_UPLOAD_REORDER=1` (port del PR abierto de upstream [zortos293/Lichii#2652](https://github.com/zortos293/Lichii/pull/2652), de NoobOFN/Lichii intel-xe3-clean-v2): una subida a un búfer que solo usó trabajo que la GPU ya terminó va a la tanda de subidas en vez de cortar el render pass. En OoT sobre Intel Arc eran ~32 cortes por cuadro, y cada uno guarda y recarga toda la imagen: apunta directo al costo de GPU del emulador (~6–8 ms por cuadro en la traza del 24/11). Log al arrancar: `LICHII_UPLOAD_REORDER`.
- `LICHII_COMMIT_GROW=1` (idea de [HeyListen 526591cabb](https://github.com/Sacrappy/HeyListen/commit/526591cabb635c03aba5919b323b35ffdd3b13e3)): el umbral de texturas está atado al "commit" que le queda a Windows (RAM + archivo de paginación). Si la paginación puede crecer, solo crece cuando un pedido no entra, y el emulador nunca hace ese pedido porque antes recorta las texturas → quedan recortadas toda la sesión. Ahora, con menos de 4 GiB de commit libre, un hilo aparte pide un bloque y lo devuelve al toque (como mucho cada 10 s; deja de intentar tras 6 intentos sin que el límite suba). Log: `LICHII_COMMIT_GROW: … the limit went from X to Y MiB`.

Arreglo (siempre activo): un rescan cancelado de la lista de juegos no pierde los updates registrados (Restart podía arrancar el juego sin su update). Port de Fritchii d65ae21a20 (upstream 913e63a4a1, tomvita).

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT girando la cámara rápido en el campo y entrando a zonas nuevas: tirones y fps. En el log, la línea `image pool` (cuánto se reusa) y si aparece `LICHII_COMMIT_GROW`.
2. Que no haya texturas rotas, basura o parpadeos nuevos (si aparecen: `LICHII_IMAGE_POOL=0`; geometría o efectos rotos: `LICHII_UPLOAD_REORDER=0`).
3. Otro juego cualquiera.

## Esta versión (28/11, backlog completo)

**Objetivo: todo el backlog de mejoras de otros forks portado (pedido de Pedro: "aplicá todo ya"), detrás de variables, con lo que aplica a la Claw prendido en PRUEBA-vars.bat (ítem 30).** Sigue todo lo de la versión anterior (TEX_SAME, HANDLE_TABLE_COUNT, ASTC_DEFER=2, preset calidad, LSFG x2).

Portado de conongnang/Lichii (rama oot-amd-perf), prendido en la prueba:
- `LICHII_ASYNC_TRANSLATE=1` ([ce43cb4c62](https://github.com/conongnang/Lichii/commit/ce43cb4c62)): sombreadores nuevos traducidos en un hilo de trabajo mientras su dibujo se saltea.
- `LICHII_HELD_BUILD_INLINE=1` (18a5a8ea89, zortos293#321), `LICHII_WAIT_PRIORITIZE=1`, `LICHII_COLD_SKIP=1`, `LICHII_NEW_PIPELINE_BUDGET=1`, `LICHII_DESTROY_SHARE=1` ([b6f3f01292](https://github.com/conongnang/Lichii/commit/b6f3f01292)).
- `LICHII_SCENE_TRIM=1`, `LICHII_DEAD_TARGETS=1` (resto de [604697d0b1](https://github.com/conongnang/Lichii/commit/604697d0b1)).
- `LICHII_TRANSLATION_CACHE=1` (1c143b26a4).

Portado, apagado en la prueba: `LICHII_LOAD_HOLD`, `LICHII_OOT_PREFLUSH` (c2c4659ff3), `LICHII_TC_BIG_BUDGET` (697d022f48), `LICHII_TC_UPLOAD_STALE` (35fad16c7a), `LICHII_PRESENT_DROP` (73b976f556), `LICHII_ROBUST_BUFFER2` (fd17892691; en AMD va solo). Para AMD van solos (no tocan la Claw): CCD con más L3 en Ryzen X3D (cf6c1ac54d), consultas de oclusión en el driver de AMD (29fd333435), mips desparejos de BC (b6f3f01292), varyings noperspective en mesh (085b7ddf0e). Arreglos chicos: límites de ASTC en los shaders de decodificación (51c7cf42d2), transform feedback (f21515eebc), TIC nulo (3cd33847c2), redondeo FRINT del JIT (Fritchii 2ef3934eea).

Nuevo nuestro:
- `LICHII_ASTC_RAM_CACHE=1` (idea de HeyListen 9282de40c2): capa en RAM (512 MB, `LICHII_ASTC_RAM_CACHE_MB`) del caché de ASTC ya convertido; sin `LICHII_ASTC_DISK_CACHE` no toca el disco. Log: `ASTC disk cache in 10 s: N hits (M from RAM ...)`.
- `LICHII_ASTC_DEFER_US=4000`: el reparto de ASTC por tiempo de GPU medido con timestamps. Log: `LICHII_ASTC_DEFER_US: N ASTC transcodes timed, X ms per guest MiB`.

Ya estaban (no hizo falta portar): tela/pelo bajo 60 fps y heap de texturas (`LICHII_OOT_TEX_GAP`), pacing de frame gen de CheezyEmu, conservar imágenes re-creadas (`LICHII_TC_THRASH_GUARD`), SPIRV inline globals (upstream), claves de atributos (nuestro CanonicalizeNative), blobs del driver de la misma sesión (upstream #2349), páginas calientes (`LICHII_HOT_PAGES`), escrituras sin OnCPUWrite (`LICHII_GUEST_FAST`).

Qué probar: OoT, el recorrido de siempre, entrando a una zona que no visitaste en esta sesión; mirar tirones al entrar y fps. Si algo se rompe, poner en 0 las variables del ítem 30 de a una.

## Esta versión (28/11, mañana)

**Objetivo: menos trabajo repetido con texturas (todos los juegos, OoT en especial) + upstream al día.** Sigue todo lo anterior: preset `calidad` (FSR 4, salida 1600x900), `LICHII_ASTC_DEFER=2` (texturas ASTC repartidas, 2 por cuadro), `LICHII_ASTC_ASYNC=0`, `LICHII_BUF_BATCH_PLAIN=1`, LSFG x2.

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat, ítem 27):
- `LICHII_TEX_SAME=2`: antes de volver a subir una textura (hasta 8 MiB) que el juego reescribió, compara sus bytes con los de la última subida (XXH3); si son iguales no la sube ni la convierte (en la Claw cada ASTC re-subida es una conversión en la GPU). Las que escribió la GPU nunca se saltean. Idea de NX2navi ([5eef43742d](https://github.com/tangerineturtle1/NX2navi/commit/5eef43742db6e798cdef7c8e3f1e9b7949dc871d): en una RTX 5090, de ~50.000 a ~500 re-subidas en el campo). Cada 600 cuadros, en el log: `LICHII_TEX_SAME ... uploads checked, N with the same bytes (MiB, ASTC), skipped`. Con `1` solo mide.

Del relevamiento de Pedro (28/11), también en PRUEBA-vars.bat:
- `LICHII_HANDLE_TABLE_COUNT=1` (ítem 28): la tabla de luces de OoT (una sombra por luz) se liga solo hasta la cantidad de luces del cuadro que dice la propia tabla; las entradas de atrás son restos que nombran texturas que el juego ya reusó y que, si una escritura de la GPU las marcó, se re-subían (gigabytes al cerrar la pausa, según Longshot). Port de Longshot b9bd74a25 (#2258, Veix) vía [HeyListen 1bd249f12b](https://github.com/Sacrappy/HeyListen/commit/1bd249f12bb89e6cd97c93132e7fa7a63f612667), en `EvaluateTextureHandles`. Solo corta tablas con ese formato exacto; cualquier otra se liga entera.
- `LICHII_ASTC_DEFER_MAXWAIT=30` (ítem 29): con el reparto de ASTC, ninguna textura espera más de 30 cuadros aunque haya cola. Opcional `LICHII_ASTC_DEFER_KB`: presupuesto por tamaño por cuadro en vez de por cantidad.

Nuevo de upstream (nx2 al 28/11): #2664 (fast draw no pierde una escritura que termina cruzando un resolve), #2657 (búferes uniformes del post-proceso con el uso correcto), #2653/#2647 (TLD.SCR.LZ.MS), #1595 (fsr4-vk con el descriptor viejo en Linux; en Windows ya lo hacíamos con reintento), #2619/#2622/#2624/#2643/#2628/#2623 (nvdrv/host1x: cierres y valores del juego validados), #2649, #2641, #2606, #2610, #2662.

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en el recorrido de siempre, abriendo y cerrando la pausa un par de veces: "game FPS", tirones, y que ninguna textura quede "congelada" (si pasa: `LICHII_TEX_SAME=1`).
2. Otro juego cualquiera (texturas animadas o que cambian, por el ítem 27).

## Esta versión (26/11, madrugada)

**Objetivo: menos esperas de la GPU por copias de búferes (todos los juegos, OoT en especial) + upstream al día.** Sigue todo lo anterior (preset `calidad` con FSR 4 construido en segundo plano, `LICHII_OOT_UPSCALE_OUT=0.833`, `LICHII_ASTC_ASYNC=1`, QUERY_WAIT_LAST, PRESENT_SKIP_1TO1, LSFG x2, etc.).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat, ítem 26):
- `LICHII_BUF_BATCH_PLAIN=1`: las copias de búferes con barreras que no vienen del búfer de subidas (staging dedicado o búfer a búfer de la GPU) entran en la misma tanda que las subidas (`UploadBatch`). Varias copias seguidas sin conflicto entre ellas comparten una barrera antes y una después, en vez de dos barreras cada una (cada barrera hace que la GPU termine todo lo anterior). La tanda se graba antes de cualquier otro comando y antes del envío: mismo orden y mismo tick. En la traza del 24/11 ese sitio (`vk_buffer_arena.cpp`, copia con barreras) pesaba ~1,9 ms por cuadro. En el log: `LICHII_BUF_BATCH_PLAIN=1: in-order buffer copies share the upload batch's barriers`.

Nuevo de upstream (nx2 al 26/11 02:46 UTC):
- #2609: el hilo de fences para sincronizado con su espera (evita un cuelgue/crash al cerrar o cambiar de juego).
- #2608: el texture cache descarta vistas sin subrecurso que coincida (vistas inválidas, todos los juegos).
- #2614: el traductor de shaders no vuelve a recorrer phis opacas (shaders que tardaban o colgaban la compilación).
- #2605: shader warm no abre cada archivo suelto del RomFS (arranque más rápido con mods/RomFS sueltos).
- #2591 (fuente compartida de respaldo), #2603, #2601, #2583 (CI).

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y campo de Hyrule, a batería: "game FPS" contra la versión anterior; mirar que no haya texturas, agua, pasto o geometría rotos (si los hay: `LICHII_BUF_BATCH_PLAIN=0` en el ítem 26).
2. Otro juego cualquiera (por el ítem 26 y los arreglos de upstream).
3. Si sacás una traza (`EDEN_DKB_FRAME_TRACE=1` + `EDEN_DKB_GPU_SITES=1`), el sitio de copias de `vk_buffer_arena.cpp` debería bajar; y el log trae `LICHII_BUF_COPIES` (cuántas copias por segundo y de dónde).

## Esta versión (25/11, tarde)

**Objetivo: más fps en OoT bajando el costo de FSR 4 + upstream al día.** Sigue todo lo de la madrugada (QUERY_WAIT_LAST, PRESENT_SKIP_1TO1, preset `calidad` con FSR 4, LSFG x2, etc.).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat, ítem 23):
- `LICHII_OOT_UPSCALE_OUT=0.833`: FSR 4 (o XeSS / FSR 3.1) reconstruye a 1600x900 en vez de 1920x1080 y el pase que escribe en la imagen del juego lo estira a 1080p con bilineal. En la traza del 24/11 FSR 4 costaba ~7 ms de los ~38 ms de cada cuadro y depende de la salida: a 1600x900 son ~30 % menos píxeles (~2 ms menos, 1–2 fps más). En el log: `LICHII_OOT_UPSCALE_OUT=0.833: scene ... -> upscaler 1600x900 -> target 1920x1080`. Con 0 (o borrando la línea) vuelve a como estaba.

De la sesión manual de hoy (sin código nuevo de GPU): preset de OoT en la configuración de gráficos por juego, `LICHII_BUF_COPY_STATS=1` (diagnóstico de copias de búferes en el log), `LICHII_ASTC_DISK_CACHE` probado y vuelto a apagar, historial de los últimos 15 logs en `user\log\historial`.

Nuevo de upstream (nx2 al 25/11 tarde):
- #2576: el búfer de subidas mira su primera región antes de dar la vuelta (evita pisar datos que la GPU todavía lee: corrupción/parpadeos, todos los juegos).
- #2573: generaciones de vistas de imagen reservadas antes de retirarlas (sigue al #2566 de OoT con FSR).
- #2577 (R2P con máscara inmediata) y #2567 (phi con operandos inmediatos en SPIR-V): arreglos de shaders.
- #2578: se revierte #2482 (bloom de MKW), #2582 notas.

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y campo de Hyrule, a batería: "game FPS" contra la versión de la madrugada.
2. Imagen: si se nota más blanda que antes, probar `0.9` (1728x972) o `0` en el ítem 23 de PRUEBA-vars.bat.
3. Otro juego para descartar regresiones (por #2576 y los arreglos de shaders).

## Esta versión (25/11, madrugada)

**Objetivo: menos GPU por cuadro en OoT** (la traza del 24/11 mostró que en la Claw OoT está limitado por la GPU, ~38 ms por cuadro) **+ upstream al día.** Sigue todo lo anterior (preset `calidad` con FSR 4, LSFG x2, HOT_PAGES, GUEST_FAST, image reaper, TC_NO_GPU_WAIT, BOOT_DRIVER_THREADS, OOT_FRAME_CARRY).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat, ítem 19):
- `LICHII_QUERY_WAIT_LAST=1`: al copiar los resultados de las consultas de oclusión, la GPU espera solo la última de cada tanda (las consultas terminan en orden) en vez de esperar una por una. Upstream ya lo hacía solo en AMD (~5 ms por cuadro allá); en la traza de la Claw ese sitio pesa ~1,6 ms.
- `LICHII_PRESENT_SKIP_1TO1=1`: si la imagen ya llega del tamaño con que se muestra (OoT con FSR 4/XeSS sale a 1080p), no se pasa otra vez por el FSR 1 del present (EASU a 1:1 + afilado, ~0,7 ms). Se muestra 1:1 con bilineal. Solo se pierde el afilado extra del present.

Nuevo de upstream (nx2 al 25/11 03:12 UTC):
- #2466: la GPU recibe el trabajo grabado antes cuando se queda sin nada que hacer (MKW: −5 % de tiempo por cuadro). Puede ayudar en OoT, que está limitado por la GPU.
- #2483: las páginas que escribió la GPU y hay que leer de vuelta se juntan en una sola copia.
- #2566: versión oficial de nuestro arreglo de la marca de efectos de OoT con FSR (reemplaza la nuestra, mismo efecto).
- #2539 (geometría tras un submit a mitad de dibujo), #2482 (bloom de MKW), #2551 (opción de mantener el tamaño de la ventana), #2555, #2549, #2542; #2484 entró y se revirtió (#2568).

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y campo de Hyrule, a batería: "game FPS" contra la versión anterior (antes 24–27).
2. Que no haya objetos que parpadeen o desaparezcan (si pasa: `LICHII_QUERY_WAIT_LAST=0`), ni imagen más blanda que antes (si molesta: `LICHII_PRESENT_SKIP_1TO1=0`).
3. Otro juego para descartar regresiones.

## Esta versión (24/11, tarde)

**Objetivo: upstream al día + arreglos de OoT de conongnang/Lichii.** Sigue todo lo anterior (presets `calidad`/`rapido`/`consola`/`dibujo`, FSR 4 con reintento del backend, LSFG x2, HOT_PAGES, GUEST_FAST, image reaper, TC_NO_GPU_WAIT).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat):
- `LICHII_BOOT_DRIVER_THREADS=1`: durante "Loading Shaders" el driver compila con todos los hilos, no con la mitad (port de conongnang/Lichii f6612f5a6, de Longshot). Solo acorta la carga; en juego queda igual.
- `LICHII_OOT_FRAME_CARRY=1`: con FPS Unlock y menos de 60 fps, el reloj del día y la telaraña del Árbol Deku guardan las fracciones de cada cuadro (antes, a 46 fps el día corría al 77 % de la velocidad real). Port de conongnang/Lichii 647d88045 (Longshot #1828). No cambia los fps.

Arreglo (siempre activo, solo evita un uso de memoria liberada):
- Con FSR 3/FSR 4 en OoT, la marca de efectos (Navi, luciérnagas, polvo) ya no usa una vista de la escena que se borró entre la niebla y la marca: se saltea ese cuadro (log "OoT effects mark skipped"). Port de conongnang/Lichii 6c003b9ce (Fritchii bbcfe6f90d). Puede evitar cuelgues/device lost con FSR.

Nuevo de upstream (nx2 al 24/11 15:39 UTC):
- #2465: el buffer cache también borra búferes sin usar hace 3600 cuadros por debajo de 512 MiB (menos RAM en juegos de Switch 2).
- #2523: SPIR-V conserva las pseudo-operaciones de flags (arreglo de shaders), #2533 avisos HDR al juego, #2259 (JIT), #2491, #2524, #2467.

Qué probar (con PRUEBA.bat o un PRUEBA-<preset>.bat, se actualizan solos):
1. Cuánto tarda "Loading Shaders" al abrir OoT (comparar con lo de antes).
2. OoT con `rapido` o `calidad` (FSR 4): que no haya cuelgues; si en el log aparece "OoT effects mark skipped", es el arreglo actuando.
3. OoT con FPS Unlock: que el día y la noche pasen a ritmo normal.
4. Otro juego, para descartar regresiones.

## Esta versión (24/11, mediodía)

**Objetivo: menos esperas de texturas en OoT (y todos los juegos) + upstream al día.** Sigue todo lo anterior (escalador elegible con FSR 4, LSFG x2, HOT_PAGES, GUEST_FAST, image reaper).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat):
- `LICHII_TC_NO_GPU_WAIT=1`: port de conongnang/Lichii d7b86404f2 (vía 604697d0b1). El recolector de texturas, al pasar el umbral "esperado" de memoria, borraba también imágenes que dibujó la GPU, y cada una obliga a esperar a la GPU para copiarla de vuelta (en OoT, girar la cámara borró 304 de 408 imágenes con 40 esperas). Ahora esas solo se borran pasando el umbral crítico o si falta memoria, y dentro de cada pasada van al final. Apunta a las esperas `texture` del log (~280 ms cada 10 s el 22/11). Puede usar algo más de RAM de video.

Nuevo de upstream (nx2 al 24/11 06:34 UTC, para todos los juegos):
- #2517: los búferes origen de copias sparse se mantienen hasta que la GPU termina (arreglo de corrupción).
- #2502: parar un juego ya no dispara el apagado varias veces.
- #2512 (log de Z24 emulado), #2478, #2418 (LDN), tests y CMake.

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y campo de Hyrule girando la cámara rápido: tirones y "game FPS"; en el log la categoría `texture` (antes ~280 ms por 10 s).
2. Que la RAM no se dispare en sesiones largas (si pasa, `LICHII_TC_NO_GPU_WAIT=0`).
3. Otro juego cualquiera, para descartar regresiones.

## Versión del 23/11, noche

**Objetivo: más FPS en OoT bajando el trabajo de la CPU** (en la Claw OoT va con la CPU al ~100 % y el log muestra ~890 ms de esperas "buffer" cada 10 s). Sigue todo lo de la versión de la tarde (0.667 + XeSS, image reaper, LSFG x2) y upstream al día (nx2 al 23/11 15:45 UTC: #2495 dumps de cuadros, #2498 capturas PNG en el Álbum).

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat):
- `LICHII_HOT_PAGES=1`: port de conongnang/Lichii a9a832442e (kraibse). Después de cada subida a la GPU, Lichii protege contra escritura las páginas copiadas, y la próxima escritura del juego produce una falla que la desprotege: en OoT ~25.000 llamadas al sistema y ~130.000 páginas por segundo. Una página que el juego reescribe dos veces en 128 cuadros pasa a "caliente": queda sin proteger y se vuelve a subir como mucho una vez por cuadro. Medido en PC (Kokiri): cuadro 25,9 → 24,7 ms, CPU del hilo de la GPU 14,5 → 13,8 ms.
- `LICHII_GUEST_FAST=1`: port de conongnang/Lichii 855f205be6 (Fritchii EXP35). Las escrituras del juego en memoria que la GPU nunca escribió ya no esperan el candado del buffer cache que el hilo de la GPU tiene mientras dibuja: se juntan y se aplican antes del próximo dibujo. Medido en PC (Castle Town): caminando 52 → 57 fps y menos tirones. `2` = también páginas que escribió la GPU (más agresivo, no se usa).

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y en el campo de Hyrule: fps de juego (el número de "game FPS" con LSFG), y en el log las esperas `buffer` (antes ~890 ms por 10 s).
2. Que no haya texturas, agua, pasto o geometría rotos ni parpadeos nuevos. Si los hay: en PRUEBA-vars.bat poner `LICHII_HOT_PAGES` y `LICHII_GUEST_FAST` en 0 (de a uno, para saber cuál fue).
3. Algún otro juego (`LICHII_HOT_PAGES` actúa en todos; `LICHII_GUEST_FAST` solo en juegos de Switch 2) para descartar regresiones.

## Versión del 23/11, tarde

**Objetivo: más FPS en OoT con XeSS a ~720p.** Además, Lichii upstream al día (nx2 al 23/11, 15 commits nuevos), conservando GPL, LICHII_SMART_FAST, LICHII_WARM_TESS, XeSS, render scale y FSR 1440 de OoT, thrash guard, staging prewarm y LICHII_S2_FIXED_COUNTER.

Nuevo nuestro (apagado salvo en PRUEBA-vars.bat):
- `LICHII_OOT_AUTO_PASS=1`: con una escala propia (`LICHII_OOT_RENDER_SCALE=0.667`, escena 1308x736) el juego usa un pase de agrandado que Lichii no conocía, y XeSS nunca entraba. Ahora, si en un cuadro con cámara de escena aparece un pase que lee la escena (formato E5B9G9R9, tamaño de la escena) y escribe una imagen 16:9 más grande (B10G11R11), se toma como el pase de agrandado y XeSS lo reemplaza desde el cuadro siguiente. Todas las demás verificaciones siguen; si algo no coincide, queda el pase del juego. Log: `LICHII_UPSCALE_LEARNED`.
- `LICHII_IMAGE_REAPER=1`: las texturas borradas se destruyen en un hilo aparte (port de conongnang/Lichii 493e7fa5, de Longshot #792/#1914: −70 % de tiempo liberando imágenes en el hilo de render, p99 de 10,9 a 3,4 ms al llegar al campo de Hyrule, medido en NVIDIA). Con poca memoria vacía la cola enseguida.

Nuevo de upstream (para todos los juegos, sin variables):
- #2481: corta los envíos a la GPU en los bordes de render pass (port de conongnang/Longshot): la GPU empieza antes.
- #2449: sin trabajo de más del hilo de render cuando está apagado (nuestro caso): menos CPU por dibujo.
- #2215 / #2173: menos trabajo por dibujo en el buffer cache (medido en DK Bananza, ayuda a cualquier juego con mucho dibujo).
- #1640: los búferes presentados se liberan por fences cuando ya se compusieron.
- #2485 / #2488: texturas retiradas se mantienen hasta su tick (arreglo de corrupción/cuelgues), #2464 SMAA/FSR 3 sin bordes viejos, #2459 Mario Kart World, #2470 / #2452 DK Bananza y Kirby, #2480 shaders.

Qué probar (con PRUEBA.bat, se actualiza solo):
1. OoT en Kokiri y en el campo de Hyrule: fps (con LSFG x2), nitidez comparada con la escala del bat principal, y si en el log aparecen `LICHII_UPSCALE_LEARNED` y `XeSS evaluated`.
2. Tirones al girar la cámara rápido y al entrar/salir de zonas (image reaper).
3. Algún otro juego que uses, para ver que nada se rompió.
- Si 0.667 se ve peor o más lento: en PRUEBA-vars.bat cambiar `0.667` por `performance`.

## Versión anterior (22/11, tarde)

Lichii-arc al día con Lichii upstream (nx2 al 22/11 14:00 UTC, 17 commits nuevos), conservando GPL, LICHII_SMART_FAST, LICHII_WARM_TESS, XeSS, render scale y FSR 1440 de OoT, thrash guard, staging prewarm y LICHII_S2_FIXED_COUNTER.

Nuevo de upstream (para todos los juegos):
- #2421: en GPUs sin formato de profundidad D24 (caso Intel Arc) los sombreadores redondean la profundidad a valores D24 como en la Switch: menos z-fighting, sombras con rayas y objetos que parpadean/atraviesan.
- #2361: Windows conserva la protección de memoria rápida (fastmem) al liberar memoria del juego en partes: menos cuelgues/corrupción raros en juegos que mapean y desmapean mucho.
- #2415: el GPU retoma escrituras de registros partidas entre llamadas GPFIFO (gráficos rotos ocasionales).
- #2386: frame gen Optical Flow con búsqueda de bloques gruesa→fina (menos artefactos si usás frame gen).
- #2435 Xenoblade 2 (tablas de color), #2416 Hyrule Warriors (sombreador de decals), #2411 Wonder S2 Edition a 60 fps integrado, #2436 OpenGL, #2420 archivos en Windows.
- #2425: hilo de render separado (estilo Fritchii) — **apagado** (EDEN_NX2_RENDER_FOLLOWER); no se prende en la prueba porque no está probado con GPL.

Qué probar: OoT (sesión normal; mirar sombras, pasto y objetos lejanos que antes parpadeaban) y cualquier otro juego que tuviera parpadeo de geometría o z-fighting. Si usás frame gen, compararlo.

## Versión del 22/11, madrugada

Lichii-arc al día con Lichii upstream (nx2 al 22/11), conservando GPL, LICHII_SMART_FAST, LICHII_WARM_TESS, XeSS, render scale y FSR 1440 de OoT, thrash guard y staging prewarm.

Nuevo de upstream (para todos los juegos):
- #2414: la copia de texturas lineales ya no escribe más allá de su destino (cuelgues/corrupción en texturas lineales).
- #2393: las texturas ASTC grandes se decodifican por tandas que reusan la memoria libre (en la Claw ya iba por tandas; ahora reusa mejor la imagen).
- #2396: espera a la GPU en tramos + vigía opcional de GPU colgada (apagado por defecto).
- #2406: FlyHigh (frame gen neuronal) como opción de Windows: solo si lo elegís a mano en frame gen; el `flyhigh.dll` no viene en el release de prueba, así que ahí cae solo a Optical Flow.
- #2405: Mod Store (menú nuevo, no cambia nada si no lo abrís).

Nuevo nuestro (apagado salvo en PRUEBA.bat):
- `LICHII_S2_FIXED_COUNTER=1`: en juegos de Switch 2 el contador del juego no se acelera con CPU Boost/Overclock (port de mariohbd/Lichii@8d2746e8 vía Orchid). Solo cambia algo si usás Boost/Overclock.

Qué probar: OoT (sesión normal, ver que no haya texturas rotas) y algún juego de Switch 2 con CPU Boost si lo usás (velocidad del juego/animaciones normales).

- La primera carga puede tardar más: cambian versiones de caché de sombreadores.
- LICHII_OOT_TEX_GAP=1 enciende el parche de compactación de texturas de upstream.

## 13/12: build-167

- Merge de Lichii hasta #3487 (pantalla de ajustes nueva con ajustes rápidos por juego, y salida para el tambor RenHDrum). Forks sin novedades.
- El caché de pipelines del driver se guarda una vez al terminar la carga si creció (antes, con el umbral de 256 MiB, cada arranque del build-166 tardaba 90 s). Se saca `LICHII_BIG_PIPELINE_CACHE_MIN_MIB=32`.
- Al cerrar, el caché de 9 GB se libera avisando que el cierre sigue avanzando (el build-166 pasaba el límite de 20 s y salía forzado).
- Precisión de GPU: queda baja (`LICHII_OOT_GPU_ACC=normal`), +1 a +2,5 fps en Kokiri.

## 13/12 noche: build-168

- El escalado 3/4 del juego (`e40f5efb`, ~5 ms por cuadro) es una red neuronal: 176 HMMA por hilo. Con `LICHII_XMX_HMMA` cada HMMA 16x8x16 usaba 4 multiplicaciones 8x16x16 de la Arc con la mitad de las columnas y de K en cero. Nuevo `LICHII_XMX_HMMA_T=1`: calcula D^T = B^T·A^T, que llena el bloque 8x16 entero, así son 2 multiplicaciones y 5 escrituras menos a memoria compartida por HMMA. Tiene su propio self-test bit a bit al arrancar (el log dice "fp16, transposed"); si falla, vuelve solo al camino anterior.

## 14/12: build-169
- Traza del 168: el escalado del juego (e40f5efb) bajó de 5,0 a 3,7 ms con LICHII_XMX_HMMA_T. La GPU queda ~7,6 ms por cuadro ociosa mientras el hilo de render graba pases largos (100+ dibujos): IdleGpuAwaitsWork no mandaba nada con un render pass abierto.
- `LICHII_IDLE_FLUSH_IN_PASS=16`: con la GPU sin trabajo y 16+ dibujos grabados desde el último envío, se corta el pase y se manda.
- `LICHII_MASK_ABS_FOLD=1`: Eglantine e999b93c49 (IABS de máscaras de predicado, vkDeviceLost en NVIDIA con Mario Kart World).
- Revisado sin aplicar: HeyListen/Longshot ASTC opaco a BC1 (ya lo tenemos: astc_opaque) y gris a BC5 (mismo tamaño que BC3, no ahorra); Eglantine nx2-experimental (NVN por HLE, ScarletNX, page tracker: otra arquitectura); audio sin cortes de Eglantine 3fad93614e (choca con nuestro sink_stream y no hay cortes reportados); NX2navi, conongnang, Fritchii y upstream sin novedades; Triforce no se pudo leer (host bloqueado).
