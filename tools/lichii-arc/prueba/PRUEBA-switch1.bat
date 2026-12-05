@echo off
setlocal EnableExtensions DisableDelayedExpansion
REM ==========================================================================
REM  PRUEBA-switch1 - Lichii-arc con juegos de Switch 1 (BotW, TotK, ...)
REM
REM  Lo mismo que PRUEBA.bat (baja solo el exe y PRUEBA-vars.bat nuevos, copia
REM  las lineas "set" de OoT-Lichii-Arc.bat y suma PRUEBA-vars.bat), pero en vez
REM  de abrir OoT:
REM    - si arrastras el archivo del juego sobre este bat, abre ese juego;
REM    - si no, abre lichii-prueba.exe con la lista y elegis el juego.
REM  Prende siempre el diagnostico (LICHII_DIAG=1): cada cuadro de mas de
REM  100 ms queda en el log como "LICHII_HITCH" con su causa, y L3+R3 deja una
REM  marca. Al cerrar el emulador copia el log a log-switch1.txt (se pisa).
REM
REM  PRUEBA_MODO=limpio (set antes de llamarlo, o PRUEBA-switch1-limpio.bat):
REM  sin las variables de prueba ni las del bat de OoT, solo el diagnostico.
REM  Sirve para ver si alguna variable pensada para OoT le hace mal a Switch 1.
REM ==========================================================================
cd /d "%~dp0"
set "PRUEBA_EXE=lichii-prueba.exe"
set "PRUEBA_BASE=%~dp0OoT-Lichii-Arc.bat"
set "PRUEBA_URL=https://github.com/nitramvi/Lichii-arc/releases/download/prueba-claw"
set "PRUEBA_JUEGO=%~1"
set "PRUEBA_TIENE="
if exist "%~dp0lichii-prueba.version" set /p PRUEBA_TIENE=<"%~dp0lichii-prueba.version"
if not exist "%~dp0%PRUEBA_EXE%" set "PRUEBA_TIENE="
set "PRUEBA_HAY="
curl.exe -s -L --fail -o "%~dp0lichii-prueba.version.tmp" "%PRUEBA_URL%/lichii-prueba.version" && set /p PRUEBA_HAY=<"%~dp0lichii-prueba.version.tmp"
if exist "%~dp0lichii-prueba.version.tmp" del "%~dp0lichii-prueba.version.tmp"
if defined PRUEBA_HAY if not "%PRUEBA_TIENE%"=="%PRUEBA_HAY%" (
  echo Bajando la version nueva de prueba: %PRUEBA_HAY%
  curl.exe -s -L --fail -o "%~dp0PRUEBA-vars.bat.tmp" "%PRUEBA_URL%/PRUEBA-vars.bat" && move /y "%~dp0PRUEBA-vars.bat.tmp" "%~dp0PRUEBA-vars.bat" >nul
  curl.exe -L --fail -o "%~dp0%PRUEBA_EXE%.tmp" "%PRUEBA_URL%/lichii-prueba.exe" && move /y "%~dp0%PRUEBA_EXE%.tmp" "%~dp0%PRUEBA_EXE%" >nul && (echo %PRUEBA_HAY%)>"%~dp0lichii-prueba.version"
)
if not exist "%~dp0PRUEBA-vars.bat" curl.exe -s -L --fail -o "%~dp0PRUEBA-vars.bat" "%PRUEBA_URL%/PRUEBA-vars.bat"
if not exist "%~dp0%PRUEBA_EXE%" (
  echo No pude bajar el exe de prueba. Bajalo a mano del release prueba-claw, renombralo a %PRUEBA_EXE% y copialo a %~dp0
  pause
  exit /b 1
)

if /i "%PRUEBA_MODO%"=="limpio" (
  echo Modo limpio: sin variables de prueba, solo diagnostico.
  goto :diag
)

REM --- 1) La misma configuracion que el bat de OoT (sus lineas "set") ---
if exist "%PRUEBA_BASE%" (
  for /f "usebackq tokens=* delims=" %%L in (`findstr /r /i /c:"^[ 	]*set[ 	][ 	]*[^/]" "%PRUEBA_BASE%"`) do (
    set "PRUEBA_LINEA=%%L"
    call :aplicar
  )
)
REM --- 2) Variables de prueba (las mismas que usa OoT) ---
if exist "%~dp0PRUEBA-vars.bat" call "%~dp0PRUEBA-vars.bat"

:diag
REM --- 3) Diagnostico siempre prendido ---
set "LICHII_DIAG=1"
REM --- 3b) Precision de GPU baja para Switch 1 (solo esta corrida; PRUEBA-vars deja la global en
REM     alta para OoT). BotW con alta (05/12): ~150 descargas de textura y esperas de consultas por
REM     segundo, cada una frena a la CPU hasta que la GPU termina. yuzu sin tirones usaba Normal.
REM     PRUEBA_SW1_ACC=alta la deja como esta.
if /i not "%PRUEBA_SW1_ACC%"=="alta" set "LICHII_GPU_ACCURACY=low"

REM --- 4) Lanzar ---
set "PRUEBA_LOG=%~dp0user\log\eden_log.txt"
REM (sin bloques entre parentesis: el nombre del juego puede tener parentesis)
if not defined PRUEBA_JUEGO goto :lista
echo Lanzando %PRUEBA_EXE% con el juego que arrastraste.
start "" /wait "%~dp0%PRUEBA_EXE%" -g "%PRUEBA_JUEGO%"
goto :log
:lista
echo Abriendo %PRUEBA_EXE%: elegi el juego en la lista.
start "" /wait "%~dp0%PRUEBA_EXE%"
:log
if exist "%PRUEBA_LOG%" copy /y "%PRUEBA_LOG%" "%~dp0log-switch1.txt" >nul && echo Log copiado a log-switch1.txt
goto :fin

:aplicar
call set "PRUEBA_LINEA=%%PRUEBA_LINEA:lichii-menu3.exe=%PRUEBA_EXE%%%"
call %PRUEBA_LINEA%
exit /b 0

:fin
endlocal
