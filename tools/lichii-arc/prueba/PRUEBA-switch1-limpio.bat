@echo off
REM Switch 1 sin las variables de prueba ni las del bat de OoT, solo el diagnostico. Usa PRUEBA-switch1.bat.
set "PRUEBA_MODO=limpio"
call "%~dp0PRUEBA-switch1.bat" %*
