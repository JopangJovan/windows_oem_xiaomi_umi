@echo off
rem Installs all Xiaomi Mi 10 (umi) drivers with Windows' own pnputil. Run as administrator, then restart once.
rem Needs test signing (bcdedit /set testsigning on) and a UEFI image with the ACPI tables from Platform\ACPI.
setlocal
set D=%~dp0Drivers
net session >nul 2>&1 || (echo Please run this as administrator. & pause & exit /b 1)
rem The GPU can be started only once per boot, so its driver must not be replaced while it runs.
sc query QCDX 2>nul | find "RUNNING" >nul && (
  reg add HKLM\SYSTEM\CurrentControlSet\Services\QCDX /v Start /t REG_DWORD /d 4 /f >nul
  echo The GPU driver is running. It is now switched off for the next start.
  echo Please restart Windows and run this file again.
  pause & exit /b 2
)
echo == Certificates
for %%c in (umi-cs.cer umi-test.cer) do (
  certutil -f -addstore Root "%D%\Cert\%%c" >nul
  certutil -f -addstore TrustedPublisher "%D%\Cert\%%c" >nul
)
for %%d in (qcscm qcabd qctree qcspmi qcpmic qcgpio qcpmicgpio qcgpi qci2c-ext qci2c qcsyscache qcsmmu-main qcsmmu-gpu qcpep qcpil) do (
  echo == SoC\%%d
  pnputil /add-driver "%D%\SoC\%%d\*.inf" /install
)
for %%d in (WLAN Bluetooth Touch Haptics Battery Audio Sensors NFC Flash Infrared NPU Camera GPU) do (
  echo == %%d
  pnputil /add-driver "%D%\%%d\*.inf" /install
)
echo == Lock screen
powershell -NoProfile -ExecutionPolicy Bypass -File "%D%\LockScreen\lockscreen-classes.ps1"
echo Done. Please restart Windows.
pause
