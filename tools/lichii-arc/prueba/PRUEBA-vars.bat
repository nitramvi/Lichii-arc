@echo off
REM ==========================================================================
REM  Variables de la prueba de Lichii-arc (1 = prendida, 0 = apagada).
REM  Lo llama PRUEBA.bat despues de copiar la configuracion del bat principal.
REM  Se baja solo del release prueba-claw junto con cada exe nuevo.
REM ==========================================================================
REM (17/12) NUNCA SALTEAR DIBUJOS: el destello blanco al levantar una planta o piedra eran dibujos
REM      salteados mientras se armaba un shader nuevo (hasta 1.514 en 10 s). Apagadas COMPUTE_SKIP,
REM      ASYNC_TRANSLATE, COLD_SKIP y NEW_PIPELINE_BUDGET, y native_async_draws=0 como en el bat
REM      principal (PRUEBA.bat solo copia sus "set", no sus cambios de qt-config.ini).
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; $c=Get-Content $f; if (-not ($c -match '^native_async_draws=')) { $c += 'native_async_draws\default=false'; $c += 'native_async_draws=0' }; $c -replace '^native_async_draws\\default=.*','native_async_draws\default=false' -replace '^native_async_draws=.*','native_async_draws=0' | Set-Content $f"
set "LICHII_COMPUTE_SKIP=0"
REM (17/12) PRECOMPILADO COMPLETO: ademas de los archivos de shaders, se leen TODOS los archivos del
REM      juego (paquetes de actores, modelos, NDSR) para sacar los shaders que faltaban (pelo de los
REM      kokiri, cofres, rocas, follaje). La primera vez rearma el precompilado (largo, una sola vez).
REM      LICHII_WARM_FIND: el log dice si encontro los shaders de pixeles que hicieron esperar el 17/12.
set "LICHII_WARM_FULL_SCAN=1"
REM (29/12) TESELACION: el terreno del bosque Kokiri usa teselacion y el precompilado no la armaba
REM      ("0 tessellated entries"): 9 pipelines nuevos = trabas de 1,4-2,4 s en la partida de Pedro.
REM      WARM_TESS la suma al precompilado (rearma una vez, ~40 min enchufada); TESS_FALLBACK arma
REM      rapido primero (sin optimizar) la que falte en juego, en vez de frenar el dibujo.
set "LICHII_WARM_TESS=1"
set "LICHII_TESS_FALLBACK=1"
set "LICHII_WARM_FIND=e4a779f74ace2271,a95ed480059fc569,abd911d4a467f33c,52ac2b1807218d6c,7aa0c54394d3b7c1,744b67de4436acc6,82bb8d7e5e28a4fd,d75d6945fda246f6,a1b05ebe883af279,20e063201651aa66,6852c8a9b1a14240,871ddd944a3d15e7,8339fd7b02c3729e,a0103459d8f16b82,ac45be05a7d13047,504a4ec76f224bbd,971faabe40d996b7,1418a05ea5c50187"
set "LICHII_DRAW_HISTORY_GUARD=1"
set "LICHII_TC_THRASH_GUARD=1"
set "LICHII_STAGING_PREWARM=1"
set "LICHII_MEM_PREWARM=0"
REM (17/12) LICHII_INTEL_MEM_POOL=1: reusa la memoria de GPU liberada en vez de pedirla de nuevo al driver
REM      (al entrar a Kokiri, 160 ms por cuadro pidiendo memoria). Sin el prewarm (que choca con el commit).
set "LICHII_INTEL_MEM_POOL=1"
set "LICHII_OOT_TEX_GAP=1"
REM 7) (noche) LICHII_ZERO_TRIM_CAP=1: la limpieza de memoria en ceros de Windows se hace en
REM    pedazos de 1 MiB (upstream #2233, de Fritchii): una sola llamada larga frenaba al juego.
set "LICHII_ZERO_TRIM_CAP=1"
REM 8) (madrugada) LICHII_FILE_LOG=1: anota en el log las carpetas del juego y los archivos de
REM    voces/sonido/idioma que lee, para ver por que salen voces en ingles. Solo diagnostico.
set "LICHII_FILE_LOG=1"
REM 9) (22/11) LICHII_S2_FIXED_COUNTER=1: en juegos de Switch 2 el reloj del juego no se acelera
REM    con CPU Boost/Overclock (de Orchid/mariohbd). Sin efecto con el reloj de CPU normal.
set "LICHII_S2_FIXED_COUNTER=1"
REM 10) (23/11 tarde) Escala de OoT ~720p CON XeSS: LICHII_OOT_RENDER_SCALE=0.667 dibuja la escena a
REM    1308x736 (era 1440x810) y LICHII_OOT_AUTO_PASS=1 reconoce el pase de agrandado del juego a esa
REM    escala para que XeSS lo reemplace (antes quedaba el escalado del juego, feo y lento).
REM    En el log tiene que aparecer "LICHII_UPSCALE_LEARNED" y despues "XeSS evaluated".
REM    SI SE VE PEOR O MAS LENTO: cambiar 0.667 por performance (la escala del bat principal).
REM    (23/11 13:30) AUTO_PASS en 0: Pedro prefiere el escalado del juego (ver 12).
set "LICHII_OOT_RENDER_SCALE=performance"
set "LICHII_OOT_ALLOW_PADDING=0"
set "LICHII_OOT_AUTO_PASS=0"
REM 12) (23/11 tarde) LICHII_IMAGE_REAPER=1: las texturas que se borran se destruyen en un hilo
REM    aparte y no en el hilo de la GPU (de conongnang/Longshot: menos tirones al girar la camara y
REM    al entrar a zonas). 0 = como antes.
set "LICHII_IMAGE_REAPER=1"
REM 13) (23/11 noche) Menos CPU por cuadro (la Claw en OoT va con la CPU al ~100 %):
REM    LICHII_HOT_PAGES=1: las paginas que el juego reescribe en cada cuadro dejan de protegerse
REM    contra escritura (OoT: ~25.000 llamadas al sistema por segundo menos; -5 %% de tiempo por
REM    cuadro medido en PC). LICHII_GUEST_FAST=1: las escrituras del juego en memoria que la GPU
REM    nunca escribio no esperan el candado que el hilo de la GPU tiene mientras dibuja (las
REM    esperas "buffer" del log). Los dos de conongnang/Lichii y Fritchii. 0 = como antes.
REM    SI APARECEN TEXTURAS O GEOMETRIA ROTA: poner los dos en 0.
set "LICHII_HOT_PAGES=1"
set "LICHII_GUEST_FAST=1"
REM 14) (24/11) LICHII_TC_NO_GPU_WAIT=1: el recolector de texturas ya no borra imagenes que dibujo la
REM    GPU (cada una obliga a esperar a la GPU para copiarla de vuelta: las esperas "texture" del
REM    log) salvo pasando el umbral critico de memoria; primero borra las que se tiran sin copiar.
REM    Port de conongnang/Lichii (d7b86404f2). 0 = como antes. Si sube mucho la RAM: ponerlo en 0.
set "LICHII_TC_NO_GPU_WAIT=1"
REM 16) (24/11 tarde) LICHII_BOOT_DRIVER_THREADS=1: en "Loading Shaders" el driver compila con todos
REM    los hilos (antes la mitad) hasta que arranca el juego; despues vuelve a lo de siempre. Solo
REM    acorta la carga de shaders (de conongnang/Lichii f6612f5a6). 0 = como antes.
set "LICHII_BOOT_DRIVER_THREADS=1"
REM 17) (24/11 tarde) LICHII_OOT_FRAME_CARRY=1: con FPS Unlock y menos de 60 fps, el reloj del dia y
REM    la telarana del Arbol Deku ya no pierden las fracciones de cada cuadro (a 46 fps el dia iba al
REM    77 %% de la velocidad real; a 23-27 fps tambien se atrasa). De conongnang/Lichii 647d88045
REM    (Longshot). No cambia fps. 0 = como antes.
set "LICHII_OOT_FRAME_CARRY=1"
REM 19) (25/11) Menos trabajo de GPU por cuadro (OoT en la Claw esta limitado por la GPU, ~38 ms):
REM    LICHII_QUERY_WAIT_LAST=1: al copiar los resultados de las consultas de oclusion se espera solo
REM    la ultima de cada tanda y no cada una (como ya se hacia en AMD; ~1,6 ms por cuadro en la traza).
REM    LICHII_PRESENT_SKIP_1TO1=1: si la imagen ya llega del tamano de la pantalla (FSR 4/XeSS a 1080p),
REM    no se pasa otra vez por el FSR 1 del present (~0,7 ms; pierde solo el afilado extra del present).
REM    0 = como antes. Si aparecen objetos que parpadean o desaparecen: LICHII_QUERY_WAIT_LAST=0.
REM    (09/12) Lichii ya lo hace solo en Intel con Windows: la variable no hace falta.
set "LICHII_PRESENT_SKIP_1TO1=1"
REM 11) (23/11) Generacion de cuadros LSFG x2 (Lossless Scaling, la misma del bat de 60 fps): el
REM    juego corre a lo que da y se ven el doble de cuadros. Solo en la config de esta sesion: el bat
REM    principal la vuelve a apagar cuando lo abris.
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^frame_gen\\default=.*','frame_gen\default=false' -replace '^frame_gen=.*','frame_gen=true' -replace '^frame_gen_type\\default=.*','frame_gen_type\default=false' -replace '^frame_gen_type=.*','frame_gen_type=0' -replace '^frame_gen_multiplier\\default=.*','frame_gen_multiplier\default=false' -replace '^frame_gen_multiplier=.*','frame_gen_multiplier=2' | Set-Content $f"
REM 12) ESCALADOR DE OoT (elegible). Cambia solo esta palabra:
REM      native = el del juego (como la Switch 2: FSR 1 + SMAA; real pero pesado)
REM      fsr3   = AMD FSR 3.1
REM      xess   = Intel XeSS (rapido, se ve "dibujado")
REM      fsr4   = AMD FSR 4.1 por fsr4-vk (version comunitaria para Vulkan; experimental en Intel,
REM               si no arranca vuelve solo a FSR 3.1). PRUEBA.bat baja fsr4-vk.dll a user\fidelityfx.
set "LICHII_OOT_UPSCALER=fsr4"
set "LICHII_FSR4_PORT=0"
REM 16) (24/11) PRECISION DE GPU para bajar CPU: LICHII_OOT_GPU_ACC = alta (la del bat principal) | normal
REM      (menos sincronizacion CPU-GPU; puede haber algun glitch). Se escribe en qt-config.ini en cada
REM      arranque, asi PRUEBA.bat y los otros bats vuelven solos a "alta".
REM      El hilo de render (EDEN_NX2_RENDER_FOLLOWER=1) lo prende PRUEBA-normal-hilo.bat.
REM      (12/12) "normal" es en realidad Baja (solo hay Baja y Alta). Probada 11-12/12: +1 a +2,5 fps
REM      en Kokiri, pero un cuelgue de GPU, congelamientos de ~1,7 s en el menu y objetos que
REM      aparecen tarde. Los objetos tardios pasan igual en alta: Pedro eligio quedarse en baja.
if not defined LICHII_OOT_GPU_ACC set "LICHII_OOT_GPU_ACC=normal"
set "PRUEBA_ACC=1"
if /i "%LICHII_OOT_GPU_ACC%"=="normal" set "PRUEBA_ACC=0"
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^gpu_accuracy\\default=.*','gpu_accuracy\default=false' -replace '^gpu_accuracy=.*','gpu_accuracy=%PRUEBA_ACC%' | Set-Content $f"
REM 17) (24/11) PRECISION DE CPU: LICHII_OOT_CPU_ACC = auto (la de siempre) | unsafe (el traductor de CPU
REM      se salta mas chequeos; mas rapido, puede haber errores de calculo raros). Se vuelve a "auto" sola.
if not defined LICHII_OOT_CPU_ACC set "LICHII_OOT_CPU_ACC=auto"
set "PRUEBA_CPU=0"
if /i "%LICHII_OOT_CPU_ACC%"=="unsafe" set "PRUEBA_CPU=2"
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^cpu_accuracy\\default=.*','cpu_accuracy\default=false' -replace '^cpu_accuracy=.*','cpu_accuracy=%PRUEBA_CPU%' | Set-Content $f"
REM 18) (24/11) RESOLUCION INTERNA DEL EMULADOR: LICHII_OOT_RES = 1x (normal) | 075 (todo a 0,75x: tambien el
REM      pase de 1920x1080 de 32 dibujos del final del juego, ~8 ms de GPU, y la salida de FSR 4). Vuelve sola a 1x.
if not defined LICHII_OOT_RES set "LICHII_OOT_RES=1x"
set "PRUEBA_RES=3"
set "PRUEBA_RES_DEF=true"
if /i "%LICHII_OOT_RES%"=="075" set "PRUEBA_RES=2"
if /i "%LICHII_OOT_RES%"=="075" set "PRUEBA_RES_DEF=false"
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^resolution_setup\\default=.*','resolution_setup\default=%PRUEBA_RES_DEF%' -replace '^resolution_setup=.*','resolution_setup=%PRUEBA_RES%' | Set-Content $f"
REM 20) (25/11) CACHE DE TEXTURAS ASTC EN DISCO: la Arc 140V no tiene ASTC y convierte cada textura nueva
REM      en la GPU. Al entrar a una zona/escena nueva (25/11: 240 texturas, congelon de varios segundos)
REM      se guardan ya convertidas; la proxima vez se copian del disco. Hasta 2 GB en user\.
REM      APAGADA el 25/11: en la Claw leer del disco tardo ~30 ms por textura (5 s cada 10 s) contra
REM      ~2 ms de convertirla en la GPU: muchos mas tirones. No volver a prender sin arreglar la lectura.
set "LICHII_ASTC_DISK_CACHE=0"
REM 21) (25/11) DIAGNOSTICO: copias de buferes de la GPU por origen, cada 10 s en el log (LICHII_BUF_COPIES).
set "LICHII_BUF_COPY_STATS=1"
REM 22) (25/11) HISTORIAL DE LOGS: antes de cada arranque guarda el log de la sesion anterior en
REM      user\log\historial (se quedan los ultimos 15), para poder comparar sesiones viejas.
if exist "user\log\eden_log.txt" (
  if not exist "user\log\historial" mkdir "user\log\historial"
  powershell -NoProfile -Command "$s='user\log\eden_log.txt'; $d='user\log\historial'; $t=(Get-Item $s).LastWriteTime.ToString('yyyy-MM-dd_HH-mm'); Copy-Item $s (Join-Path $d ('eden_log_'+$t+'.txt')) -Force; Get-ChildItem $d -Filter 'eden_log_*.txt' | Sort-Object LastWriteTime -Descending | Select-Object -Skip 15 | Remove-Item -Force"
)
REM 23) (25/11 tarde) SALIDA DEL ESCALADOR MAS CHICA: FSR 4 / XeSS / FSR 3.1 reconstruyen a esa
REM      fraccion del destino del juego (0.833 = 1600x900 en vez de 1920x1080) y el pase de
REM      escritura lo estira con bilineal. FSR 4 cuesta ~7 ms por cuadro a 1080p en la Claw y
REM      baja con los pixeles de salida (~30 %% menos a 1600x900). Si se ve muy blando: 0 (apagado).
REM      30/11 noche (punto 2 del plan, pedido de Pedro): FSR 4 a 1080p completo (0 = apagado).
REM      02/12 (traza en Kokiri): a 1080p completo FSR 4 costaba 7,1 ms contra 5,2 a 0.833 y
REM      Pedro no noto mas nitidez jugando: vuelve a 0.833.
set "LICHII_OOT_UPSCALE_OUT=0.833"
REM 25) (25/11) TEXTURAS ASTC EN SEGUNDO PLANO: en vez de convertirlas en la GPU en el cuadro que las usa
REM      (congelones al entrar por primera vez a una zona), se decodifican en hilos del procesador y aparecen
REM      unos cuadros despues. Para volver al modo anterior: 0.
REM      APAGADO el 26/11: en el bosque de dia quedaron texturas sin cargar (todo oscuro, como de noche).
set "LICHII_ASTC_ASYNC=0"
REM 26) (26/11) COPIAS DE BUFERES JUNTAS: las copias de buferes con barreras (desde buferes de staging o
REM      de buferes de la GPU) se juntan en la misma tanda que las subidas: varias copias seguidas sin
REM      conflicto comparten una barrera antes y una despues en vez de dos cada una (la traza del 24/11:
REM      ~1,9 ms por cuadro en ese sitio). Si aparece algo roto (texturas, geometria): 0.
set "LICHII_BUF_BATCH_PLAIN=1"
REM 26) (26/11) TEXTURAS ASTC REPARTIDAS: se siguen convirtiendo en la GPU (rapido, sin texturas faltantes
REM      por segundos), pero como mucho N por cuadro; las demas esperan al cuadro siguiente (negras unos
REM      cuadros). Al entrar a una zona nueva, en vez de un congelon de 2-6 s. 0 = apagado.
REM      26/11: 2 por cuadro (pedido de Pedro: bajon mas suave al entrar a zonas nuevas).
set "LICHII_ASTC_DEFER=2"
REM 27) (28/11) TEXTURAS IGUALES: si el juego reescribe una textura (hasta 8 MiB) con los mismos bytes, no se
REM      vuelve a subir ni a convertir (idea de NX2navi). 1 = solo medir (LICHII_TEX_SAME en el log),
REM      2 = medir y saltear. Si alguna textura no se actualiza (queda "congelada"), poner 1.
set "LICHII_TEX_SAME=0"
REM 28) (28/11) TABLA DE LUCES DE OoT: se ligan solo las sombras de las luces del cuadro (las demas entradas
REM      son restos que nombran texturas ajenas y las hacian re-subir, p. ej. al cerrar la pausa). Port de
REM      Longshot #2258 via HeyListen. 0 = como antes.
set "LICHII_HANDLE_TABLE_COUNT=1"
REM 29) (28/11) Reparto de ASTC (item 26): ninguna textura espera mas de 30 cuadros (~1 s) aunque haya cola.
REM      LICHII_ASTC_DEFER_KB=N reparte por tamano (KiB por cuadro) en vez de por cantidad (vacio = por cantidad).
set "LICHII_ASTC_DEFER_MAXWAIT=30"
REM 30) (28/11 manana) TODO EL BACKLOG: mejoras de conongnang, Fritchii y HeyListen portadas hoy. Cada una
REM      tiene su variable; 0 (o borrar la linea) = como antes.
REM      Sombreadores nuevos (primera vez en cada zona):
REM      - LICHII_ASYNC_TRANSLATE: los sombreadores nuevos se traducen en otro hilo mientras su dibujo se
REM        saltea, en vez de frenar el hilo de la GPU (conongnang ce43cb4c62: esperas de 40-600 ms a 1-70).
REM      - LICHII_HELD_BUILD_INLINE: un dibujo que tiene que esperar su sombreador lo compila el mismo
REM        hilo en vez de hacer fila detras de los demas (zortos293#321).
REM      - LICHII_WAIT_PRIORITIZE: los sombreadores que un dibujo va a esperar pasan al frente de la fila.
REM      - LICHII_COLD_SKIP: los dibujos de sombras (solo profundidad) tambien se pueden saltear mientras
REM        se compila su sombreador (conongnang b6f3f01292: 12,6 de 16 s de esperas eran esos).
REM      - LICHII_NEW_PIPELINE_BUDGET: como mucho 8 ms por cuadro traduciendo sombreadores nuevos.
REM      Memoria de texturas:
REM      - LICHII_DESTROY_SHARE: las imagenes borradas se destruyen de a 1/8 por cuadro (no 3 GB de golpe).
REM      - LICHII_SCENE_TRIM: al cambiar de region se sueltan las texturas de la anterior mientras carga.
REM      - LICHII_DEAD_TARGETS: los render targets que el juego dejo de usar se borran antes (mercado).
REM      - LICHII_ASTC_RAM_CACHE: el resultado de convertir cada textura ASTC queda en RAM (512 MB); si el
REM        juego la vuelve a crear, se copia en vez de convertirla otra vez (idea de HeyListen).
REM      - LICHII_ASTC_DEFER_US: el reparto de ASTC (item 26) por tiempo real de GPU medido (us por
REM        cuadro) en vez de por cantidad; hasta medir la primera, sigue LICHII_ASTC_DEFER=2.
REM      CPU:
REM      - LICHII_TRANSLATION_CACHE: cache por hilo de direcciones de la GPU (conongnang 1c143b26a4).
REM      Portadas pero apagadas aca (no aplican a la Claw o pueden empeorar; prenderlas para probar):
REM      LICHII_LOAD_HOLD=1 (el primer cuadro de cada zona espera sus sombreadores: dibujo entero, pero
REM      congela mientras compila), LICHII_OOT_PREFLUSH=1 (mas copias de GPU; ayuda si la CPU es el
REM      limite), LICHII_TC_UPLOAD_STALE=1 (manchas blancas de niebla tras sesiones largas, mas subidas),
REM      LICHII_TC_BIG_BUDGET=1 (placas de 10 GB o mas), LICHII_PRESENT_DROP=1 (sin frame gen),
REM      LICHII_ROBUST_BUFFER2=1 (en AMD ya va solo).
REM      (28/11 15:10) Apagadas tras la prueba de Pedro ("super frenado", 15 fps): el hilo de la GPU paso
REM      de 35 a 63 ms por cuadro subiendo texturas y la GPU quedo esperando (700-1100 MHz, 1-3 W).
REM      Sin aciertos que lo paguen: TEX_SAME (5 de 2030), ASTC_RAM_CACHE (2 de ~600), DEAD_TARGETS e
REM      IMAGE_POOL (imagenes borradas y vueltas a crear ~96/s), ASTC_DEFER_US=4000 (demasiado justo:
REM      36000 usos esperando), SCENE_TRIM. Queda LICHII_ASTC_DEFER=2 como antes.
REM      (28/11 15:16) Error de diagnostico: las dos partidas eran en Windows "Equilibrado" (GPU a 1 GHz);
REM      con y sin estas variables dio igual (65,7 vs 65,9 ms). En Maximo rendimiento: 20-25 fps, como el
REM      26/11. Vuelven a prenderse; ASTC_DEFER_US sube a 8000 (con 4000 esperaban demasiadas).
REM      (28/11 15:25, OoT en Maximo rendimiento) Apagadas: ASTC_DEFER_US (estima por tamano, pero cada
REM      conversion cuesta ~1,5 ms fija: dejo pasar 64 texturas chicas en un cuadro = tiron de 0,5 s en el
REM      seg. 84), TEX_SAME (0 de 399) y ASTC_RAM_CACHE (0 de 33). Queda el reparto LICHII_ASTC_DEFER=2.
set "LICHII_ASYNC_TRANSLATE=0"
set "LICHII_HELD_BUILD_INLINE=1"
set "LICHII_WAIT_PRIORITIZE=1"
set "LICHII_COLD_SKIP=0"
set "LICHII_NEW_PIPELINE_BUDGET=0"
set "LICHII_DESTROY_SHARE=1"
set "LICHII_SCENE_TRIM=1"
set "LICHII_DEAD_TARGETS=1"
set "LICHII_ASTC_RAM_CACHE=0"
set "LICHII_ASTC_DEFER_US=0"
REM    (09/12) LICHII_TRANSLATION_CACHE salio: Lichii trae su propia cache de direcciones de GPU.
REM 31) (28/11 tarde) MEMORIA Y GPU:
REM      - LICHII_IMAGE_POOL=1: las texturas/render targets que el recolector borra quedan unos segundos
REM        para reusarse en vez de crear imagenes nuevas (OoT crea ~80 por segundo al mover la camara).
REM        Port del PR abierto de upstream zortos293/Lichii#1955. Log cada 10 s: "image pool".
REM        Si aparecen texturas rotas o basura en pantalla: 0.
REM      - LICHII_COMMIT_GROW=1: cuando a Windows le queda poco "commit" (RAM + paginacion), le pide mas
REM        para que el archivo de paginacion crezca ANTES de recortar las texturas toda la sesion. Idea de
REM        HeyListen 526591cabb. Log: "LICHII_COMMIT_GROW". Sirve si la paginacion puede crecer (minimo
REM        menor que maximo, o administrada por el sistema).
REM      - LICHII_UPLOAD_REORDER=1: una subida a un bufer que la GPU ya termino de usar va a la tanda de
REM        subidas sin cortar el render pass (OoT en Intel Arc cortaba ~32 por cuadro, cada corte guarda y
REM        vuelve a cargar toda la imagen). PR abierto de upstream zortos293/Lichii#2652 (de NoobOFN).
REM        Si aparecen geometria o efectos rotos: 0.
set "LICHII_IMAGE_POOL=1"
REM    (09/12) LICHII_UPLOAD_REORDER ya viene siempre en Lichii.
set "LICHII_COMMIT_GROW=1"
REM 15) PRESETS DE OoT (24/11). Si LICHII_OOT_PRESET tiene valor, pisa escalador y escala de arriba:
REM      calidad = FSR 4 a 1440x810 -> 1080p (el mas lindo; ~24-27 fps a bateria)
REM      rapido  = FSR 4 a 960x540  -> 1080p (mas fps, FSR 4 disimula la baja resolucion)
REM      consola = el escalado propio del juego, como la Switch 2 (FSR 1 + SMAA)
REM      dibujo  = XeSS a 960x540 -> 1080p (el mas rapido, se ve "dibujado")
REM      Vacio (set "LICHII_OOT_PRESET=") = usa LICHII_OOT_UPSCALER y LICHII_OOT_RENDER_SCALE sueltos.
REM      (10/12) Pedro eligio consola como base: PRUEBA.bat lo usa salvo que otro bat ponga otro preset.
if not defined LICHII_OOT_PRESET set "LICHII_OOT_PRESET=consola"
if /i "%LICHII_OOT_PRESET%"=="calidad" set "LICHII_OOT_UPSCALER=fsr4"
if /i "%LICHII_OOT_PRESET%"=="calidad" set "LICHII_OOT_RENDER_SCALE=performance"
if /i "%LICHII_OOT_PRESET%"=="rapido" set "LICHII_OOT_UPSCALER=fsr4"
if /i "%LICHII_OOT_PRESET%"=="rapido" set "LICHII_OOT_RENDER_SCALE=ultra"
if /i "%LICHII_OOT_PRESET%"=="consola" set "LICHII_OOT_UPSCALER=native"
if /i "%LICHII_OOT_PRESET%"=="consola" set "LICHII_OOT_RENDER_SCALE=performance"
if /i "%LICHII_OOT_PRESET%"=="dibujo" set "LICHII_OOT_UPSCALER=xess"
if /i "%LICHII_OOT_PRESET%"=="dibujo" set "LICHII_OOT_RENDER_SCALE=ultra"
REM      xess   = XeSS a 1440x810 -> 1080p (misma resolucion que calidad, para comparar velocidad)
REM      ahorro = FSR 4 a 960x540 -> 1600x900 (modo IA / menos potencia: lo que mas baja es el costo
REM               de FSR 4; los dibujos del juego casi no bajan con la resolucion)
if /i "%LICHII_OOT_PRESET%"=="xess" set "LICHII_OOT_UPSCALER=xess"
if /i "%LICHII_OOT_PRESET%"=="xess" set "LICHII_OOT_RENDER_SCALE=performance"
if /i "%LICHII_OOT_PRESET%"=="ahorro" set "LICHII_OOT_UPSCALER=fsr4"
if /i "%LICHII_OOT_PRESET%"=="ahorro" set "LICHII_OOT_RENDER_SCALE=ultra"
if /i "%LICHII_OOT_PRESET%"=="ahorro" set "LICHII_OOT_UPSCALE_OUT=0.833"
REM      Banco (29/12): BANCO_OOT_RENDER_SCALE=<0.5..1> pisa la escala de la escena (consola = 1440x810;
REM      0.95 = ~1824x1026, los mismos pixeles que HeyListen a 1728x1080). Solo lo pone el guion del banco.
if defined BANCO_OOT_RENDER_SCALE set "LICHII_OOT_RENDER_SCALE=%BANCO_OOT_RENDER_SCALE%"
if /i "%LICHII_OOT_UPSCALER%"=="native" set "EDEN_NX2_DLSS_REPLACEMENT=native"
if /i "%LICHII_OOT_UPSCALER%"=="fsr3" set "EDEN_NX2_DLSS_REPLACEMENT=fsr"
if /i "%LICHII_OOT_UPSCALER%"=="xess" set "EDEN_NX2_DLSS_REPLACEMENT=xess"
if /i "%LICHII_OOT_UPSCALER%"=="fsr4" set "EDEN_NX2_DLSS_REPLACEMENT=fsr"
if /i "%LICHII_OOT_UPSCALER%"=="fsr4" set "LICHII_FSR4_PORT=1"
REM 32) (29/11) Traza de GPU en Kokiri (36 ms por cuadro): la mascara de profundidad del escalado
REM      (ocarina_depth_mask, modo 3 del bat principal) cuesta ~0,9 ms por cuadro. Modo 2 = sin ella (la
REM      mascara de color sigue). Si aparecen estelas en lo que se mueve solo (agua, fuego, gente), volver a 3.
REM      29/11: Pedro no vio estelas y gano 1-2 fps (39,3 ms vs 40,8): queda en 2.
set "LICHII_OOT_AUTO_MASK_MODE=2"
REM 33) (29/11) Traza con contador de cortes: la GPU queda ~8,5 ms por cuadro parada esperando trabajo, y
REM      hay ~150 render passes por cuadro. 51 los corta la orden "esperar a la GPU" del juego (WFI). Con
REM      LICHII_WFI_DEFER el pass sigue (como en Mac/MoltenVK) y la barrera se graba al cerrarlo.
REM      Si aparece algo raro en la imagen (parpadeos, sombras o agua mal), poner 0.
set "LICHII_WFI_DEFER=1"
REM 34) (30/11) Repaso de todos los forks juntos. Del upstream (zortos293) entro: FSR4/FSR3.1 ya no
REM      reinician la historia cada vez que se mueve la camara (#2715, menos parpadeo al girar),
REM      subidas a buferes reordenadas por defecto (#2652) y arreglos varios. De Eglantine: el WFI_DEFER
REM      ahora corta igual si el pass escribe en memoria (seguridad) y LICHII_DEPTH_FEEDBACK_KEEP: cuando un
REM      dibujo lee la profundidad que ningun dibujo del pass escribio (particulas, transparencias), el
REM      pass sigue en vez de cortarse. Si aparecen sombras o niebla rara, poner 0.
set "LICHII_DEPTH_FEEDBACK_KEEP=1"
REM 35) (30/11) Punto 3 + punto 1 del plan con Pedro (llegar a 30 fps parejos en Kokiri):
REM      - EDEN_NX2_ASTC_FUSED=1 (upstream #2518): en la Claw las texturas ASTC ya se recomprimen a BC3
REM        (el log dice "re-compressed to BC3"); ahora en UN solo paso de GPU en vez de decodificar a
REM        RGBA8 y despues comprimir. Menos tiron al entrar a zonas nuevas. Texturas raras -> 0.
REM      - EDEN_NX2_LAYER_UPLOAD_MIB=32 (upstream #2613): de un array de texturas grande se sube solo
REM        la capa que cambio, no el array entero.
REM      - LSFG con flujo al 50% (02/12; antes 75%, y automatico = 100%; costaba 1,6 ms): la generacion de cuadros cuesta ~2,3 ms;
REM        al 75% deberia bajar ~0,5-1 ms. Si los cuadros generados se ven peor, borrar esta linea.
set "EDEN_NX2_ASTC_FUSED=1"
REM    (09/12) EDEN_NX2_LAYER_UPLOAD_MIB salio: Lichii ya sube solo las capas que cambiaron.
powershell -NoProfile -Command "$f='user\config\qt-config.ini'; (Get-Content $f) -replace '^frame_gen_flow_scale_auto\\default=.*','frame_gen_flow_scale_auto\default=false' -replace '^frame_gen_flow_scale_auto=.*','frame_gen_flow_scale_auto=false' -replace '^frame_gen_flow_scale\\default=.*','frame_gen_flow_scale\default=false' -replace '^frame_gen_flow_scale=.*','frame_gen_flow_scale=50' | Set-Content $f"
REM 36) (30/11 noche) Punto 3 del plan: OCCLUSION FLAGS (port de Fritchii). OoT hace cientos de
REM      dibujos por cuadro solo para preguntar "se ve algo de esto?" (soles, luces, objetos tapados).
REM      Cada uno usaba una consulta de la GPU; ahora los que no pintan nada escriben una marca en
REM      memoria y la respuesta sale de ahi, sin consulta. 1 = prendido, 2 = verificar (las consultas
REM      siguen mandando y el log cuenta si la marca coincide), 0 = apagado.
REM      Si algo desaparece o titila (lens flare del sol, objetos lejanos), poner 0.
set "LICHII_OCCL_FLAG=1"
REM    (10/12) Arrays de texturas en el set 0 como antes del merge: el agua de Kokiri sale negra/roja con GPL + set 1.
set "EDEN_NX2_NO_SEPARATE_ARRAYS=1"
REM 50) (10/12) LICHII_INTEL_FP16=1: deja fp16 en Intel (antes se apagaba por un crash viejo de Astral Chain).
REM      La Arc 140V hace fp16 al doble de velocidad. Si algo se ve roto o se cierra: 0.
set "LICHII_INTEL_FP16=1"
REM    (10/12) EDEN_NX2_FLUSH_DRAWS=48 (envio cada 48 dibujos) probado en Kokiri: 23,9 vs 22,9 fps, dentro del ruido. No se deja.
REM 37) (30/11 madrugada) Punto 1 del plan, con la traza de Pedro: ~260 tandas de subidas por
REM      cuadro, cada una con dos esperas de la GPU. Mas o menos la mitad las cerraban copias que no lo
REM      necesitan (copias al principio del envio y copias sin barreras). LICHII_UPLOAD_COALESCE las
REM      deja juntarse con la tanda abierta. Si aparece algo roto (geometria, texturas, agua), poner 0.
set "LICHII_UPLOAD_COALESCE=1"
REM 38) (30/11) Tanda de mejoras de los otros forks, para TODOS los juegos y cualquier GPU
REM      (Intel, AMD, NVIDIA). Cada una con su variable: si algo se rompe, poner 0 la sospechosa.
REM      LICHII_TEXDECODE_EXACT: colores ASTC exactos como en la consola (redondeo y sRGB), bloques
REM      rotos en magenta como el hardware, y ETC2/EAC decodificados en placas que no los leen
REM      (AMD). De Eglantine.
set "LICHII_TEXDECODE_EXACT=1"
REM      LICHII_DMA_PRESERVE: no perder lo que la GPU escribio al copiar memoria (shaders escritos
REM      por copia, consultas pendientes, copias con filas al reves o por capas). De Eglantine.
REM      Si OoT baja de fps (puede: resuelve mas consultas en vez de dibujar a ciegas), poner 0.
set "LICHII_DMA_PRESERVE=1"
REM      LICHII_SEMA_YIELD: juegos de Switch 1 esperan el semaforo como los de Switch 2 en vez de
REM      seguir de largo. De Eglantine.
set "LICHII_SEMA_YIELD=1"
REM      LICHII_SHADER_FIXES: corrige negar/valor absoluto en conversiones float->entero de los
REM      shaders. De Eglantine. (IMUL/IMAD/PRET ya estan siempre: antes hacian fallar el shader.)
set "LICHII_SHADER_FIXES=1"
REM      LICHII_GAME_FIXES: arreglos por juego. Hoy: Kirby Switch 2 Edition no se cuelga despues
REM      del video de ayuda (Cutter Treasure Road). De Orchid.
set "LICHII_GAME_FIXES=1"
REM      LICHII_AUDIO_WATCHDOG: si se pierde el audio (auriculares, Bluetooth, cambio de salida),
REM      lo reabre solo en un segundo, en vez de quedar mudo. De Orchid.
set "LICHII_AUDIO_WATCHDOG=1"
REM      LICHII_AMD_TASK_FALLBACK: en Radeon RX 7000/9000, los dibujos task/mesh por el camino de
REM      compute (en HeyListen colgaban la GPU en el pasto de Kokiri). En la Claw no hace nada.
set "LICHII_AMD_TASK_FALLBACK=1"
REM 40) (01/12) LICHII_ADPCM_EXACT: el audio ADPCM salia con la onda invertida; dos sonidos
REM      superpuestos se podian cancelar (la Cancion del Tiempo de OoT). De Eglantine. Todos los
REM      juegos. LICHII_GAME_FIXES ahora tambien arregla el cielo negro de Pokemon Pokopia (Orchid).
set "LICHII_ADPCM_EXACT=1"
REM 41) (01/12) Cierre rapido: LICHII_BIG_PIPELINE_CACHE no reescribe el cache de pipelines del
REM      driver (7 GB en OoT) si crecio menos de LICHII_BIG_PIPELINE_CACHE_MIN_MIB (256). Antes
REM      tardaba 28 s en cada salida con zonas nuevas.
set "LICHII_BIG_PIPELINE_CACHE=1"
REM      (13/12) Desde el build-167 el cache se guarda solo al terminar la carga si crecio (codigo).
REM      LICHII_MACRO_SPLIT: si una tanda de comandos arranca otra macro de la GPU, termina la
REM      anterior en vez de pasarle los parametros de la siguiente (Kirby). De Orchid/Eglantine.
set "LICHII_MACRO_SPLIT=1"
REM 42) (02/12) Volcado de los dispatches de compute mas caros de Kokiri (traza del 02/12): el de
REM      2 ms por cuadro y los dos siguientes. Escribe lichii-compute-<hash>.spv/.txt/.env en
REM      user\log la primera vez que el juego los usa (una sola vez, no cambia nada del juego).
REM      (13/12) + e40f5efb5480e692: el escalado 3/4 del juego (810p a 1080p, ~5 ms por cuadro).
set "LICHII_DUMP_COMPUTE=1e1964184a291f00,6f9eacb79dad199c,e2ce39e630ce65f3,e40f5efb5480e692"
REM 43) (02/12) LICHII_FLOAT_ATOMIC_ADD: el dispatch de 2 ms de Kokiri suma la cubemap 64x64 con
REM      sumas atomicas de float hechas con un bucle de reintentos; con esto van por hardware
REM      (Arc, AMD y NVIDIA lo tienen). Todos los juegos que suman floats asi. Los shaders que lo
REM      usan se traducen de nuevo una vez (puede haber un tironcito al entrar). Si algo se ve
REM      raro (iluminacion, exposicion): poner 0.
set "LICHII_FLOAT_ATOMIC_ADD=1"
REM 44) (02/12) LICHII_THREAD_CPU: cada 10 s el log dice cuanto procesador usa cada hilo del
REM      emulador (100 = un nucleo entero). Desde el build 151 OoT esta limitado por el procesador.
set "LICHII_THREAD_CPU=1"
REM 45) (02/12) Pruebas de esperas (apagadas aca; las prenden PRUEBA-precision.bat y
REM      PRUEBA-sinreactivo.bat). LICHII_GPU_ACCURACY=low baja la precision de GPU a Baja solo
REM      en esa sesion, sin tocar la configuracion guardada. EDEN_NX2_NO_REACTIVE=1 saca las
REM      trampas de lectura de los juegos de Switch 2 (puede haber datos viejos: algo raro en
REM      pantalla). Miden si las esperas a la GPU (buffer, query, texture) son el freno.
REM 46) (03/12) LICHII_QUERY_SCAN_SHARED: la suma de los resultados de las consultas de oclusion
REM      en la GPU podia dar mal por posicion en algunas placas (orchid). Ahora usa la version que
REM      anda bien en todas. Todos los juegos. Si algo aparece o desaparece raro: poner 0.
set "LICHII_QUERY_SCAN_SHARED=1"
REM 47) (03/12) LICHII_XMX_HMMA: las operaciones de matrices de las redes neuronales de los juegos
REM      (en OoT, el escalador propio del juego) van por los motores de matrices de la Arc en vez
REM      de imitarse con instrucciones comunes. Al arrancar se prueba contra el resultado exacto de
REM      la consola; si no da igual, queda apagado solo. (04/12) Prendido para todos los presets:
REM      en Consola bajo la GPU de 40,7 a 28,3 ms por cuadro. Usa el acumulador de 16 bits de la
REM      placa si da igual que la consola; si no, el de 32. Para apagarlo: poner 0.
set "LICHII_XMX_HMMA=1"
REM      (13/12) LICHII_XMX_HMMA_T: el escalador del juego (e40f5efb, ~5 ms por cuadro) hace 176
REM      multiplicaciones de matrices por hilo; en la Arc cada una usaba 4 operaciones de matrices
REM      con la mitad en ceros. Transpuesta llena el bloque 8x16 entero: 2 operaciones y menos
REM      escrituras a memoria compartida. Se prueba al arrancar contra el resultado exacto de la
REM      consola; si no da igual, queda apagado solo. Para apagarlo: poner 0.
set "LICHII_XMX_HMMA_T=1"
REM 14/12 build-169: con la GPU sin trabajo, cortar el render pass y mandar lo grabado
REM (traza 14/12: ~7,6 ms por cuadro de GPU ociosa esperando lotes de dibujos). 0 = apagado.
set "LICHII_IDLE_FLUSH_IN_PASS=16"
REM Eglantine e999b93c49: IABS de mascaras de predicado sin la absoluta del driver (NVIDIA).
set "LICHII_MASK_ABS_FOLD=1"
REM 48) (03/12 noche) Estabilidad con el hilo de renderizado aparte. Todos los juegos.
REM      LICHII_VMA_LOCKS: la memoria de video se protege sola cuando dos hilos piden a la vez.
REM      LICHII_STAGING_LOCK: el area de copia compartida se usa de a un hilo por vez.
REM      LICHII_SPLIT_OWNER: solo el hilo dueno manda trabajo a la GPU; los demas le piden que lo
REM      mande (arregla una GPU quieta esperando para siempre). Si algo se cuelga: poner 0.
set "LICHII_VMA_LOCKS=1"
REM    (09/12) LICHII_STAGING_LOCK ya viene siempre en Lichii.
set "LICHII_SPLIT_OWNER=1"
REM 39) (30/11) Modo bateria: LICHII_LOW_POWER hace que los hilos que esperan duerman antes en vez
REM      de quedarse girando. Le deja los watts a la GPU. Sirve en cualquier portatil a bateria.
REM      Solo en el perfil ahorro (PRUEBA-ahorro.bat); para probarlo en otro, poner 1 aca.
if /i "%LICHII_OOT_PRESET%"=="ahorro" set "LICHII_LOW_POWER=1"
REM      fsr4: baja fsr4-vk.dll a user\fidelityfx la primera vez y cuando cambia (aca y no en
REM      PRUEBA.bat, porque PRUEBA-vars.bat es lo que se actualiza solo en la Claw)
if /i "%LICHII_OOT_UPSCALER%"=="fsr4" if defined PRUEBA_URL call :bajar_fsr4
REM 49) (09/12) Version con las 263 mejoras nuevas de Lichii (hasta el 09/12). Ver NOTAS.md.
REM      Switch 1 (05/12): deja PRUEBA-switch1.bat y PRUEBA-switch1-limpio.bat al lado de PRUEBA.bat
REM      (BotW/TotK con diagnostico; el log queda en log-switch1.txt). Se bajan una sola vez.
set "PRUEBA_RAW=https://raw.githubusercontent.com/nitramvi/Lichii-arc/prueba/tools/lichii-arc/prueba"
if not exist "%~dp0PRUEBA-switch1.bat" curl.exe -s -L --fail -o "%~dp0PRUEBA-switch1.bat" "%PRUEBA_RAW%/PRUEBA-switch1.bat"
if not exist "%~dp0PRUEBA-switch1-limpio.bat" curl.exe -s -L --fail -o "%~dp0PRUEBA-switch1-limpio.bat" "%PRUEBA_RAW%/PRUEBA-switch1-limpio.bat"
goto :eof

:bajar_fsr4
set "PRUEBA_FSR4_DIR=%~dp0user\fidelityfx"
if not exist "%PRUEBA_FSR4_DIR%" mkdir "%PRUEBA_FSR4_DIR%"
set "PRUEBA_FSR4_TIENE="
set "PRUEBA_FSR4_HAY="
if exist "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256" set /p PRUEBA_FSR4_TIENE=<"%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256"
if not exist "%PRUEBA_FSR4_DIR%\fsr4-vk.dll" set "PRUEBA_FSR4_TIENE="
curl.exe -s -L --fail -o "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256.tmp" "%PRUEBA_URL%/fsr4-vk.dll.sha256" && set /p PRUEBA_FSR4_HAY=<"%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256.tmp"
if defined PRUEBA_FSR4_HAY if not "%PRUEBA_FSR4_TIENE%"=="%PRUEBA_FSR4_HAY%" (
  echo Bajando FSR 4 ^(fsr4-vk^)...
  curl.exe -L --fail -o "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.tmp" "%PRUEBA_URL%/fsr4-vk.dll" && move /y "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.tmp" "%PRUEBA_FSR4_DIR%\fsr4-vk.dll" >nul && move /y "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256.tmp" "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256" >nul
)
if exist "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256.tmp" del "%PRUEBA_FSR4_DIR%\fsr4-vk.dll.sha256.tmp"
goto :eof
