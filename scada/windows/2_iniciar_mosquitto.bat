@echo off
title Mosquitto (broker MQTT) - NO CERRAR
cd /d "%~dp0"
echo Iniciando Mosquitto en el puerto 1883... (deja esta ventana abierta)
"C:\Program Files\mosquitto\mosquitto.exe" -c "%~dp0mosquitto.conf" -v
echo.
echo Mosquitto se detuvo. Si dice "Only one usage of each socket address",
echo ejecuta 1_configurar_una_vez_COMO_ADMINISTRADOR.bat y vuelve a intentar.
pause
