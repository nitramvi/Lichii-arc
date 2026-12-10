@echo off
REM OoT con el exe de prueba pero SIN las variables de PRUEBA-vars.bat (solo la configuracion de
REM OoT-Lichii-Arc.bat), preset calidad. Sirve para ver si un problema viene de nuestras variables
REM o del codigo de Lichii.
echo Prueba limpia: sin variables de prueba. Mirar el agua del arroyo de Kokiri.
set "LICHII_OOT_PRESET=calidad"
set "PRUEBA_MODO=limpio"
call "%~dp0PRUEBA.bat"
