@echo off
title Camara de secado - arranque
cd /d "%~dp0"

echo [1/5] Abriendo Mosquitto (broker MQTT)...
start "Mosquitto" cmd /k "%~dp02_iniciar_mosquitto.bat"
timeout /t 3 /nobreak >nul

echo [2/5] Abriendo Node-RED...
start "Node-RED" cmd /k "%~dp03_iniciar_node_red.bat"

echo [3/5] Esperando a que Node-RED responda (maximo 90 s)...
set /a n=0
:esperar
timeout /t 3 /nobreak >nul
curl.exe -s -o nul http://localhost:1880/ui && goto listo
set /a n+=3
if %n% GEQ 90 goto tarde
goto esperar
:tarde
echo   Node-RED tarda mas de lo normal; sigo de todas formas.
:listo
echo   Node-RED listo. Esperando 8 s a que arranquen OPC UA y Modbus TCP...
timeout /t 8 /nobreak >nul

echo [4/5] Abriendo el editor de Node-RED, el HMI y el reporte...
start "" "http://localhost:1880"
timeout /t 2 /nobreak >nul
start "" "http://localhost:1880/ui"
start "" "http://localhost:1880/reporte"

echo [5/5] Abriendo los clientes OPC UA y Modbus TCP...
start "Cliente OPC UA" cmd /k npx --yes opcua-commander -e opc.tcp://localhost:4840/UA/CamaraSecado

set "QMM="
for %%D in ("%USERPROFILE%\Downloads" "%USERPROFILE%\Desktop" "%USERPROFILE%\Documents" "%USERPROFILE%\OneDrive\Escritorio" "%USERPROFILE%\OneDrive\Desktop") do (
  if not defined QMM if exist "%%~D" for /f "delims=" %%F in ('where /r "%%~D" qModMaster.exe 2^>nul') do if not defined QMM set "QMM=%%F"
)
if defined QMM (
  start "" "%QMM%"
  echo   QModMaster: %QMM%
  echo   En QModMaster presiona Connect y luego Scan.
) else (
  echo   No encontre qModMaster.exe en Descargas, Escritorio ni Documentos.
  echo   Abrelo a mano desde la carpeta donde lo descomprimiste.
)

echo.
echo Listo. Deja abiertas las ventanas de Mosquitto y Node-RED durante la demostracion.
echo Recuerda: si no fijaste tgChat, envia /start al bot de Telegram.
pause
