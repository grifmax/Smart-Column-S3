@echo off
REM Full USB flash using the layout from partitions.csv.
REM
REM Do not use `pio run -t upload` for this layout: PlatformIO writes the app
REM at the legacy 0x10000 offset and boot_app0 at 0xE000, which overlaps the
REM 64 KB NVS. That causes a boot loop because app0 must start at 0x20000.
REM
REM Usage: scripts\flash-usb.cmd [COM11]

setlocal
set PORT=%1
if "%PORT%"=="" set PORT=COM11

set ROOT=%~dp0..
set PIO_PY=%USERPROFILE%\.platformio\penv\Scripts\python.exe
set ESPTOOL=%USERPROFILE%\.platformio\packages\tool-esptoolpy\esptool.py
set BOOT_APP0=%USERPROFILE%\.platformio\packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin
set BUILD=%ROOT%\.pio\build\esp32s3

if not exist "%PIO_PY%" (
  echo PlatformIO python not found: %PIO_PY%
  exit /b 1
)
if not exist "%BUILD%\littlefs.bin" (
  echo littlefs.bin not found. Run: pio run -e esp32s3 -t buildfs
  exit /b 1
)

echo Flashing firmware via %PORT%
"%PIO_PY%" "%ESPTOOL%" --chip esp32s3 --port %PORT% --baud 460800 write_flash ^
  --flash_mode dio --flash_freq 80m --flash_size 16MB ^
  0x0      "%BUILD%\bootloader.bin" ^
  0x8000   "%BUILD%\partitions.bin" ^
  0x19000  "%BOOT_APP0%" ^
  0x20000  "%BUILD%\firmware.bin"
if errorlevel 1 exit /b 1

echo Flashing filesystem
"%PIO_PY%" "%ESPTOOL%" --chip esp32s3 --port %PORT% --baud 460800 write_flash ^
  --flash_mode dio --flash_freq 80m --flash_size 16MB ^
  0x820000 "%BUILD%\littlefs.bin"
if errorlevel 1 exit /b 1

echo Done.
endlocal
