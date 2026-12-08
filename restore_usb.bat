@echo off
reg add "HKLM\SYSTEM\CurrentControlSet\Services\USBSTOR" /v Start /t REG_DWORD /d 3 /f
if errorlevel 1 (echo Restore failed. Run as administrator. & exit /b 1)
echo USBSTOR enabled. Reinsert the drive or reboot if needed.
