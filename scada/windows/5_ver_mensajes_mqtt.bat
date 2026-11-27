@echo off
title Mensajes MQTT secado/#
echo Mostrando todo lo que se publica en secado/# (Ctrl+C para salir)
"C:\Program Files\mosquitto\mosquitto_sub.exe" -h localhost -t "secado/#" -v
pause
