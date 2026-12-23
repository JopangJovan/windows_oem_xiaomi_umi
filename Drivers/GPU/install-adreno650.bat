@echo off
certutil -addstore -f Root "%~dp0umi-dev.cer"
certutil -addstore -f TrustedPublisher "%~dp0umi-dev.cer"
pnputil /add-driver "%~dp0Adreno650.inf" /install
echo Done. Reboot Windows.
pause
