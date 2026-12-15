@echo off
REM Traza de GPU (02/12): Kokiri ~3 min en Maximo rendimiento. Baja los fps (mide cada paso).
REM Deja en el log los dibujos y dispatches que mas tardan, con el hash de su shader.
set "EDEN_DKB_FRAME_TRACE=1"
set "EDEN_DKB_GPU_SITES=1"
set "EDEN_NX2_GPU_PROFILE=1"
call "%~dp0PRUEBA.bat"
