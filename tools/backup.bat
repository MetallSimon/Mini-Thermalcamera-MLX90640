@echo off
REM Backs up the stock firmware. Camera must be switched on and connected via SWD.
cd /d %~dp0..
if not exist backup mkdir backup
echo === 64 KB backup === > backup\backup_log.txt
openocd -f tools\cam.cfg -c "init" -c "reset halt" -c "stm32f1x options_read 0" -c "dump_image backup/stock_fw_64k.bin 0x08000000 0x10000" -c "dump_image backup/optionbytes.bin 0x1FFFF800 16" -c "reset run" -c "shutdown" >> backup\backup_log.txt 2>&1
echo. >> backup\backup_log.txt
echo === 128 KB attempt (may fail, that's ok) === >> backup\backup_log.txt
openocd -f tools\cam.cfg -c "init" -c "reset halt" -c "dump_image backup/stock_fw_128k.bin 0x08000000 0x20000" -c "reset run" -c "shutdown" >> backup\backup_log.txt 2>&1
type backup\backup_log.txt
echo.
echo Done. Log is in backup\backup_log.txt
pause
