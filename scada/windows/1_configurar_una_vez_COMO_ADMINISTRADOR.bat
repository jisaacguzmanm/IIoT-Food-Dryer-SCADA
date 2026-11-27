@echo off
title Configuracion inicial - Camara de secado
echo ============================================================
echo  Ejecuta este archivo UNA SOLA VEZ con clic derecho ^>
echo  "Ejecutar como administrador".
echo ============================================================
echo.
echo [1/3] Abriendo puertos en el firewall de Windows...
netsh advfirewall firewall delete rule name="Camara secado" >nul 2>&1
netsh advfirewall firewall add rule name="Camara secado" dir=in action=allow protocol=TCP localport=1883,1880,4840,502
echo.
echo [2/3] Deteniendo el servicio de Mosquitto que arranca con Windows...
net stop mosquitto >nul 2>&1
sc config mosquitto start= demand >nul 2>&1
echo      (desde ahora Mosquitto se abre con 2_iniciar_mosquitto.bat)
echo.
echo [3/3] Creando la carpeta del historial C:\SECADO_DATOS ...
if not exist "C:\SECADO_DATOS" mkdir "C:\SECADO_DATOS"
echo.
echo Listo. Puedes cerrar esta ventana.
pause
