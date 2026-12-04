@echo off
REM Builds and flashes the new firmware.
cd /d %~dp0..
make -f thermalcam.mk || goto :err
make -f thermalcam.mk flash || goto :err
echo.
echo === Flashed OK ===
pause
exit /b 0
:err
echo.
echo === FAILED - paste the output above to Claude ===
pause
