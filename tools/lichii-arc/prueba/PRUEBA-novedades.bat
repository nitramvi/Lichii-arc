@echo off
REM Version del 09/12 (263 mejoras nuevas de Lichii + lo nuestro). Usa PRUEBA.bat (se actualiza
REM solo) con el preset consola (elegido por Pedro el 10/12). Para comparar: Kokiri, unos 3 minutos, y pasar el log.
echo Prueba 09/12: jugar unos 3 minutos en Kokiri y despues pasar el log.
set "LICHII_OOT_PRESET=consola"
call "%~dp0PRUEBA.bat"
