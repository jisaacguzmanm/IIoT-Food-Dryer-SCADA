<h1 align="center">Cámara de secado de alimentos IIoT</h1>

<p align="center">
  <b>Red industrial maestro-esclavo con Modbus RTU sobre RS-485, MQTT, SCADA en Node-RED, integración por OPC UA y Modbus TCP y alertas por Telegram, construida y probada en hardware real.</b>
</p>

<p align="center"><a href="README.md">Read in English</a></p>

<p align="center">
  <img src="media/photos/system-running.jpg" height="420" alt="Sistema en funcionamiento con la HMI de Node-RED">
  &nbsp;
  <img src="media/screenshots/hmi-dashboard.jpg" height="420" alt="HMI de Node-RED">
</p>

## Descripción

Una cámara de secado retira la humedad de frutas, hierbas o granos colocados en bandejas. Este proyecto la automatiza y supervisa a escala de laboratorio, con la misma arquitectura de una planta real:

- **Nivel de campo:** un controlador maestro y dos esclavos intercambian datos por un **bus RS-485 con Modbus RTU**. Los esclavos leen un sensor de temperatura y humedad, un potenciómetro de consigna y un sensor de bandeja, y accionan un buzzer de alarma y un ventilador de extracción por PWM.
- **Control:** el maestro ejecuta un **control proporcional de temperatura** que solo actúa cuando hay una bandeja dentro, calcula cinco alarmas y entra en **modo seguro** cuando pierde la medición. El control corre en el controlador, así que sigue funcionando aunque fallen el SCADA o el WiFi.
- **Nivel de supervisión:** una pasarela ESP8266 publica la telemetría por **WiFi y MQTT** hacia un **SCADA en Node-RED** con HMI, historial en CSV, reporte diario con texto y gráfico y **alertas por Telegram**.
- **Integración con otros sistemas:** Node-RED publica el proceso mediante un **servidor OPC UA** y un **servidor Modbus TCP**, ambos con lectura y escritura.

Desarrollado para el curso *Redes de Comunicación Industrial* (Ingeniería Mecatrónica, Universidad Autónoma de Bucaramanga, noviembre de 2026).

## Aspectos destacados

- **Modbus RTU programado desde cero** en las tres placas, sin librerías: armado de tramas, CRC-16 (0xA001), silencio entre tramas, validación de respuestas, excepciones y detección de nodos caídos.
- **Protocolo UART propio** entre el ATmega328P y el ESP8266 (`$T…*CS` / `$M…*CS`, checksum XOR estilo NMEA).
- **Servidor OPC UA** con modelo de información propio: objeto `CamaraSecado` con 15 variables tipadas, 3 escribibles, con suscripciones.
- **Servidor Modbus TCP** con un mapa de 15 registros; las escrituras en los registros 11 a 13 se convierten en órdenes MQTT.
- **Bot de Telegram sin librería de bots:** llamadas HTTPS directas a `sendMessage` y `getUpdates`, con los comandos `/estado`, `/reporte` y `/ayuda`.
- **Tolerancia a fallas verificada con evidencia:** desconexión de un esclavo (modo seguro), pérdida de comunicación (última voluntad de MQTT y vigilante de 15 s) y un hallazgo documentado de bloqueo del bus RS-485.

## Arquitectura

<p align="center"><img src="docs/diagrams/architecture-wiring.png" alt="Conexiones y arquitectura de comunicación"></p>

| Tramo | Protocolo | Medio | Implementación |
|---|---|---|---|
| Sensores y actuadores ↔ esclavos | Un hilo (DHT11), digital, analógica, PWM | Pines de las placas | Librería DHT de Adafruit y E/S nativas de Arduino |
| Maestro ↔ esclavos | **Modbus RTU** (funciones 03 y 06, CRC-16) | RS-485, 3 × MAX485 | **A mano, sin librería** |
| ATmega328P ↔ ESP8266 | Tramas de texto `$T` / `$M` con checksum XOR | UART interna | **A mano, protocolo propio** |
| ESP8266 ↔ PC | WiFi + **MQTT** (JSON, última voluntad) | WiFi 2,4 GHz → Mosquitto | ESP8266WiFi, PubSubClient, ArduinoJson |
| Node-RED ↔ operador | HTTP + WebSocket | Navegador | node-red-dashboard |
| Node-RED ↔ historial | Archivos CSV + reporte HTTP | Disco y navegador | A mano, funciones de Node-RED |
| Node-RED → celular | **API de bots de Telegram** por HTTPS | Internet | **A mano**, nodos http request |
| Node-RED → otros sistemas | **OPC UA** (puerto 4840) | Red IP | node-opcua |
| Node-RED → otros sistemas | **Modbus TCP** (puerto 502, Unit ID 1) | Red IP | modbus-serial |

La configuración completa de los ocho enlaces está en [`docs/diagrams/communication-config.jpg`](docs/diagrams/communication-config.jpg).

## Hardware

| Nodo | Placa | Función y E/S |
|---|---|---|
| Maestro | Arduino UNO R3 + WiFi (ATmega328P + ESP8266) | Maestro Modbus RTU y lógica de control (ATmega328P); pasarela WiFi/MQTT (ESP8266) |
| Esclavo 1 (ID 1) | Arduino UNO R4 WiFi | DHT11 (D4), potenciómetro de consigna de 10 kΩ (A0, **entrada analógica**), buzzer (D6, **salida digital**) |
| Esclavo 2 (ID 2) | Arduino Mega 2560 | Sensor infrarrojo FC-51 (D2, **entrada digital**), ventilador de 5 V con 2N2222 y 1N4007 (D6 PWM, **salida analógica**) |
| Bus | 3 × MAX485 | Líneas A/B compartidas, GND común, DE/RE en D8 en cada nodo |
| Supervisión | PC con Windows 11 | Mosquitto 2.1.2, Node.js 22, Node-RED 5.0.10 |

<p align="center"><img src="media/photos/hardware-top-view.jpg" width="420" alt="Montaje visto desde arriba"></p>

## Lógica de control

En modo AUTO, el maestro decide la velocidad del ventilador cada segundo:

1. **Condición de operación:** sin bandeja → ventilador en 0 %.
2. **Modo seguro:** con bandeja pero sin medición confiable (esclavo 1 caído o DHT11 inválido) → ventilador al 100 %.
3. **Control proporcional:** `vel = 25 %/°C × (T − consigna)`, limitado entre 0 y 100 %.
4. **Refuerzo por humedad:** humedad ≥ 70 % → al menos 60 %.

| Bit | Alarma | Condición |
|---|---|---|
| 1 | Sobretemperatura | T ≥ consigna + 3 °C |
| 2 | Humedad alta | H ≥ 80 % |
| 4 | Esclavo 1 sin respuesta | 3 consultas fallidas seguidas |
| 8 | Esclavo 2 sin respuesta | 3 consultas fallidas seguidas |
| 16 | Dato inválido del DHT11 | 3 lecturas fallidas o fuera de rango |

El operador puede forzar el ventilador y el buzzer (AUTO / ON / OFF) desde la HMI, desde OPC UA o desde Modbus TCP; los tres caminos llegan a los mismos tópicos MQTT de órdenes.

## Resultados

| Alertas en Telegram | Comandos en Telegram | Reporte del día (texto y gráfico) |
|---|---|---|
| <img src="media/screenshots/telegram-alarm-sequence.jpg" width="230"> | <img src="media/screenshots/telegram-commands.jpg" width="230"> | <img src="media/screenshots/daily-report.jpg" width="420"> |

| Cliente OPC UA (opcua-commander) | Cliente Modbus TCP (QModMaster) |
|---|---|
| <img src="media/screenshots/opcua-client.jpg" width="460"> | <img src="media/screenshots/modbus-tcp-client.jpg" width="380"> |

Comprobación del control (monitor serie del maestro): con bandeja, T = 24,3 °C y consigna de 22,6 °C dieron **42 %** (25 × 1,7); T = 24,6 °C y consigna de 22,5 °C dieron **52 %**; al bajar la consigna a 15,6 °C se activaron la alarma 1, el buzzer y el **100 %**.

## Pruebas de falla

| Prueba | Acción | Comportamiento observado |
|---|---|---|
| Nodo desconectado | Soltar la línea B del esclavo 1 con bandeja dentro | Esclavo 1 sin respuesta, esclavo 2 en línea, ventilador al **100 % (modo seguro)**, alerta en Telegram y normalización al reconectar |
| Pérdida de comunicación | Quitar la alimentación del maestro | 18:15:01 vigilante (15 s sin datos) · 18:15:04 última voluntad `offline` · 18:16:52 `online` · 18:16:56 telemetría restablecida |
| Hallazgo: bus bloqueado | Desconectar el UNO R4 | Su MAX485 siguió alimentado desde el riel con DE/RE flotando y bloqueó el bus para los dos esclavos. Solución: resistencia de 10 kΩ de DE/RE a GND |

## Estructura del repositorio

```
IIoT-Food-Dryer-SCADA/
├── firmware/
│   ├── maestro_atmega328p_secado/   Maestro Modbus RTU y lógica de control (ATmega328P)
│   ├── maestro_esp8266_secado/      Pasarela WiFi / MQTT (ESP8266)
│   ├── esclavo1_r4_secado/          Esclavo 1: DHT11, potenciómetro, buzzer (UNO R4 WiFi)
│   ├── esclavo2_mega_secado/        Esclavo 2: FC-51, ventilador PWM (Mega 2560)
│   └── pruebas/                     Prueba local de PWM y FC-51
├── scada/
│   ├── node-red/flows_camara_secado.json   Flujo completo de Node-RED (4 pestañas)
│   └── windows/                     mosquitto.conf, configuración del firewall y arranque con un clic (INICIAR_TODO.bat)
├── docs/
│   ├── Informe_Camara_Secado_IIoT.pdf      Informe completo: teoría, diseño, resultados y manuales
│   ├── diagrams/                    Arquitectura, configuración de la comunicación y mapas de registros
│   └── web/index.html               Página interactiva: protocolos, constructor de tramas y recorrido de la señal
└── media/                           Fotos y capturas
```

## Puesta en marcha

1. **Firmware.** En Arduino IDE, instalar las placas *Arduino AVR*, *Arduino UNO R4* y *esp8266 3.1.2*, y las librerías *DHT sensor library*, *Adafruit Unified Sensor*, *PubSubClient* y *ArduinoJson 7*.
   En `maestro_esp8266_secado.ino`, configurar `WIFI_SSID`, `WIFI_PASS` y `MQTT_HOST` (la IPv4 del computador).
2. **Carga.** Esclavo 1 → *Arduino UNO R4 WiFi*; esclavo 2 → *Arduino Mega 2560*; ATmega328P → *Arduino Uno* con los DIP 3-4 en ON; ESP8266 → *Generic ESP8266 Module* con los DIP 5-6-7 en ON. Para funcionar, DIP 1-2 en ON.
3. **Computador.** Instalar Mosquitto 2, Node.js 22, Node-RED y `node-red-dashboard`. Ejecutar una vez como administrador `scada/windows/1_configurar_una_vez_COMO_ADMINISTRADOR.bat`, importar `scada/node-red/flows_camara_secado.json` y desplegar (node-opcua y modbus-serial se instalan solos; `functionExternalModules` debe estar en `true`).
4. **Telegram.** Crear un bot con @BotFather, pegar el token en el nodo *Configuración general* (`tgToken`), desplegar y enviar `/start` al bot.
5. **Ejecución.** Encender primero el Mega (alimenta el riel de 5 V), luego el R4 y el maestro, y ejecutar `INICIAR_TODO.bat`. HMI: `http://localhost:1880/ui` · Reporte: `http://localhost:1880/reporte` · OPC UA: `opc.tcp://localhost:4840/UA/CamaraSecado` · Modbus TCP: `127.0.0.1:502`, Unit ID 1.

Los manuales del programador y de uso, paso a paso, están en el [informe](docs/Informe_Camara_Secado_IIoT.pdf) (secciones 15 y 16).

## Lecciones aprendidas

- **En un bus half-duplex, los tiempos importan tanto como los bytes.** Fue necesario un silencio de 20 ms antes de cada trama del maestro para que las escrituras no se mezclaran con el ruido que capta un esclavo mientras su receptor está deshabilitado.
- **Un nodo apagado puede tumbar todo el bus RS-485** si su transceptor sigue alimentado con las líneas de control flotando; las resistencias en DE/RE (y la polarización de A/B) lo evitan.
- **El control va en el controlador.** El SCADA, OPC UA y Modbus TCP solo cambian modos; el lazo de control y el modo seguro siguen funcionando sin la red.
- **Detectar la pérdida de comunicación por dos vías independientes** (última voluntad de MQTT y vigilante de datos) garantiza la alerta aunque una falle.

## Autor

**Julio Isaac Guzmán** — Ingeniería Mecatrónica, Universidad Autónoma de Bucaramanga (UNAB), Colombia.
GitHub: [@jisaacguzmanm](https://github.com/jisaacguzmanm)

## Licencia

Publicado bajo la [licencia MIT](LICENSE).
