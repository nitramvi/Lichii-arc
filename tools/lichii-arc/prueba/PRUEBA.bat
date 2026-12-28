@echo off
setlocal EnableExtensions DisableDelayedExpansion
REM ==========================================================================
REM  PRUEBA - Lichii-arc (MSI Claw 8 AI+, Arc 140V)
REM
REM  Siempre el mismo bat y el mismo exe (lichii-prueba.exe). Cada vez que la
REM  rama "prueba" compila una version nueva, este bat la baja sola al abrirlo
REM  (compara lichii-prueba.version con la del release "prueba-claw").
REM  Que trae cada version: notas del release prueba-claw en GitHub.
REM
REM  Este bat NO modifica OoT-Lichii-Arc.bat: copia sus lineas "set" (la misma
REM  configuracion), suma las variables de prueba (PRUEBA-vars.bat, que se
REM  actualiza sola con cada version) y lanza lichii-prueba.exe
REM  en lugar de lichii-menu3.exe, sin abrir un juego (se elige en la lista).
REM  Va en la misma carpeta que esos archivos.
REM ==========================================================================
cd /d "%~dp0"
set "PRUEBA_EXE=lichii-prueba.exe"
set "PRUEBA_BASE=%~dp0OoT-Lichii-Arc.bat"
set "PRUEBA_URL=https://github.com/nitramvi/Lichii-arc/releases/download/prueba-claw"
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
if not exist "%PRUEBA_BASE%" (
  echo No encuentro OoT-Lichii-Arc.bat en esta carpeta: lanzo el exe sin configuracion extra.
  goto :nuevas
)

REM --- 1) La misma configuracion que el bat principal (sus lineas "set") ---
for /f "usebackq tokens=* delims=" %%L in (`findstr /r /i /c:"^[ 	]*set[ 	][ 	]*[^/]" "%PRUEBA_BASE%"`) do (
  set "PRUEBA_LINEA=%%L"
  call :aplicar
)

:nuevas
REM --- 2) Variables de esta prueba: estan en PRUEBA-vars.bat, que se baja junto con el exe ---
REM    PRUEBA_MODO=limpio (PRUEBA-limpio.bat): sin las variables de prueba, solo la configuracion del bat principal.
if /i not "%PRUEBA_MODO%"=="limpio" if exist "%~dp0PRUEBA-vars.bat" call "%~dp0PRUEBA-vars.bat"

REM --- 3) Lanzar Lichii sin abrir ningun juego (17/12): se elige el juego en la lista ---
REM    Para abrir uno directo, ponele la ruta en PRUEBA_JUEGO, ej.: set "PRUEBA_JUEGO=C:\Juegos\oot.nup"
echo Abriendo %PRUEBA_EXE% con la configuracion de prueba (elegi el juego en la lista)
if defined PRUEBA_JUEGO (
  REM Con un juego en la linea, Lichii abre en ventana salvo que se le pase -f: en pantalla completa
  REM como lo juega Pedro (PRUEBA_VENTANA=1 para ventana).
  if defined PRUEBA_VENTANA (start "" "%~dp0%PRUEBA_EXE%" "%PRUEBA_JUEGO%") else (start "" "%~dp0%PRUEBA_EXE%" -f "%PRUEBA_JUEGO%")
) else (
  start "" "%~dp0%PRUEBA_EXE%"
)
goto :fin

:aplicar
REM Si una variable apunta al exe principal, que apunte al de la prueba.
call set "PRUEBA_LINEA=%%PRUEBA_LINEA:lichii-menu3.exe=%PRUEBA_EXE%%%"
call %PRUEBA_LINEA%
exit /b 0

:fin
endlocal
