<h1 align="center">IIoT Food Drying Chamber</h1>

<p align="center">
  <b>Industrial master–slave network with Modbus RTU over RS-485, MQTT, a Node-RED SCADA, OPC UA and Modbus TCP integration, and Telegram alerts — built and tested on real hardware.</b>
</p>

<p align="center">
  <img alt="Modbus RTU" src="https://img.shields.io/badge/Modbus%20RTU-RS--485-1d4ed8">
  <img alt="MQTT" src="https://img.shields.io/badge/MQTT-Mosquitto-660066">
  <img alt="OPC UA" src="https://img.shields.io/badge/OPC%20UA-node--opcua-be185d">
  <img alt="Modbus TCP" src="https://img.shields.io/badge/Modbus%20TCP-port%20502-4338ca">
  <img alt="Node-RED" src="https://img.shields.io/badge/Node--RED-SCADA%20%2F%20HMI-8f0000">
  <img alt="Arduino" src="https://img.shields.io/badge/Arduino-UNO%20%C2%B7%20R4%20%C2%B7%20Mega-00979D">
  <img alt="ESP8266" src="https://img.shields.io/badge/ESP8266-WiFi%20gateway-e7352c">
  <img alt="Telegram" src="https://img.shields.io/badge/Telegram-Bot%20API-26A5E4">
  <img alt="License" src="https://img.shields.io/badge/license-MIT-green">
</p>

<p align="center"><a href="README.es.md">Leer en español</a></p>

<p align="center">
  <img src="media/photos/system-running.jpg" height="420" alt="System running with the Node-RED HMI">
  &nbsp;
  <img src="media/screenshots/hmi-dashboard.jpg" height="420" alt="Node-RED HMI dashboard">
</p>

## Overview

A food drying chamber removes moisture from fruit, herbs or grain placed on trays. This project automates and supervises one at laboratory scale, reproducing the architecture of a real plant:

- **Field level:** a master controller and two slaves exchange data over an **RS-485 bus with Modbus RTU**. The slaves read a temperature/humidity sensor, a setpoint potentiometer and a tray sensor, and drive an alarm buzzer and a PWM extraction fan.
- **Control:** the master runs a **proportional temperature controller** that only acts when a tray is inside the chamber, computes five alarms and switches to a **fail-safe mode** when the measurement is lost. Control runs on the controller, so it keeps working if the SCADA or the WiFi goes down.
- **Supervisory level:** an ESP8266 gateway publishes telemetry over **WiFi + MQTT** to a **Node-RED SCADA** that provides an HMI, a CSV historian, a daily report with text and chart, and **Telegram alerts**.
- **Plant integration:** Node-RED exposes the process through an **OPC UA server** and a **Modbus TCP server**, both with read and write access.

Developed for the *Industrial Communication Networks* course (Mechatronics Engineering, Universidad Autónoma de Bucaramanga, November 2026).

## Highlights

- **Modbus RTU written from scratch** on all three boards, with no library: frame building, CRC-16 (0xA001), inter-frame silence, response validation, exception responses and node-failure detection.
- **Custom framed UART protocol** between the ATmega328P and the ESP8266 (`$T…*CS` / `$M…*CS`, NMEA-style XOR checksum).
- **OPC UA server** with a custom information model: object `CamaraSecado` with 15 typed variables (Double, Int32, Boolean, String), 3 writable, with subscriptions.
- **Modbus TCP server** with a 15-register map; writes to registers 11–13 become MQTT commands.
- **Telegram bot without a bot library**: raw HTTPS calls to `sendMessage` and `getUpdates`, with `/estado`, `/reporte` and `/ayuda` commands.
- **Fault tolerance verified with evidence:** slave disconnection (fail-safe mode), loss of communication (MQTT Last Will + 15 s watchdog) and a documented RS-485 bus-lockup finding.

## Architecture

<p align="center"><img src="docs/diagrams/architecture-wiring.png" alt="Wiring and communication architecture"></p>

| Link | Protocol | Medium | Implementation |
|---|---|---|---|
| Sensors / actuators ↔ slaves | DHT11 one-wire, digital, analog, PWM | Board pins | Adafruit DHT library + native Arduino I/O |
| Master ↔ slaves | **Modbus RTU** (functions 03 and 06, CRC-16) | RS-485, 3 × MAX485 | **Hand-written, no library** |
| ATmega328P ↔ ESP8266 | Framed text `$T` / `$M` with XOR checksum | Internal UART | **Hand-written, custom protocol** |
| ESP8266 ↔ PC | WiFi + **MQTT** (JSON payload, Last Will) | 2.4 GHz WiFi → Mosquitto | ESP8266WiFi, PubSubClient, ArduinoJson |
| Node-RED ↔ operator | HTTP + WebSocket | Browser | node-red-dashboard |
| Node-RED ↔ historian | CSV files + HTTP report | Disk / browser | Hand-written Node-RED functions |
| Node-RED → phone | **Telegram Bot API** over HTTPS | Internet | **Hand-written**, http request nodes |
| Node-RED → other systems | **OPC UA** (port 4840) | IP network | node-opcua |
| Node-RED → other systems | **Modbus TCP** (port 502, Unit ID 1) | IP network | modbus-serial |

The full communication configuration of all eight links is in [`docs/diagrams/communication-config.jpg`](docs/diagrams/communication-config.jpg).

## Hardware

| Node | Board | Role and I/O |
|---|---|---|
| Master | Arduino UNO R3 + WiFi (ATmega328P + ESP8266) | Modbus RTU master and control logic (ATmega328P); WiFi/MQTT gateway (ESP8266) |
| Slave 1 (ID 1) | Arduino UNO R4 WiFi | DHT11 temperature/humidity (D4), 10 kΩ setpoint potentiometer (A0, **analog input**), buzzer (D6, **digital output**) |
| Slave 2 (ID 2) | Arduino Mega 2560 | FC-51 IR tray sensor (D2, **digital input**), 5 V fan via 2N2222 + 1N4007 (D6 PWM, **analog output**) |
| Bus | 3 × MAX485 | Shared A/B lines, common GND, DE/RE tied to D8 on every node |
| Supervision | Windows 11 PC | Mosquitto 2.1.2, Node.js 22, Node-RED 5.0.10 |

<p align="center"><img src="media/photos/hardware-top-view.jpg" width="420" alt="Hardware, top view"></p>

## Control logic

In AUTO mode the master decides the fan speed every second:

1. **Operating condition:** no tray → fan at 0 %.
2. **Fail-safe:** tray present but no reliable measurement (slave 1 down or invalid DHT11) → fan at 100 %.
3. **Proportional control:** `speed = 25 %/°C × (T − setpoint)`, clamped to 0–100 %.
4. **Humidity boost:** humidity ≥ 70 % → at least 60 %.

| Bit | Alarm | Condition |
|---|---|---|
| 1 | Over-temperature | T ≥ setpoint + 3 °C |
| 2 | High humidity | H ≥ 80 % |
| 4 | Slave 1 offline | 3 failed polls in a row |
| 8 | Slave 2 offline | 3 failed polls in a row |
| 16 | Invalid DHT11 reading | 3 failed or out-of-range reads |

The operator can override the fan and the buzzer (AUTO / ON / OFF) from the HMI, from OPC UA or from Modbus TCP; all three paths converge on the same MQTT command topics.

<details>
<summary><b>Data maps</b> (Modbus RTU registers, MQTT topics, OPC UA variables, Modbus TCP registers)</summary>

**Modbus RTU — slave registers**

| Slave | Register | Data | Access |
|---|---|---|---|
| 1 · UNO R4 | HR0 / HR1 | Temperature × 10 / Humidity × 10 | R |
| 1 · UNO R4 | HR2 | Buzzer 0/1 | R/W |
| 1 · UNO R4 | HR3 / HR4 | Setpoint × 10 / Potentiometer 0–1023 | R |
| 1 · UNO R4 | HR5 | DHT11 reading valid | R |
| 2 · Mega | HR0 / HR2 | Tray present / Tray counter | R |
| 2 · Mega | HR1 | Fan speed 0–100 % | R/W |

**MQTT — base topic `secado/camara1`**

| Topic | Direction | Content |
|---|---|---|
| `/telemetry` | ESP8266 → PC | JSON every 1 s |
| `/status` | ESP8266 → PC | `online` / `offline` (Last Will, retained, QoS 1) |
| `/cmd/s1`, `/cmd/s2`, `/cmd/vel` | PC → ESP8266 | Buzzer mode, fan mode, manual speed |
| `/ack` | ESP8266 → PC | Command confirmation |

**OPC UA — `opc.tcp://<pc-ip>:4840/UA/CamaraSecado`, Objects › CamaraSecado (ns=1)**

| Variables | Type | Access |
|---|---|---|
| Temperatura, Humedad, Consigna | Double | Read |
| Potenciometro, VelocidadVentilador, ContadorBandejas, Alarmas | Int32 | Read |
| BandejaPresente, Buzzer, Esclavo1EnLinea, Esclavo2EnLinea, DatosVigentes | Boolean | Read |
| ModoVentilador, ModoBuzzer | String | Read / Write |
| VelocidadManual | Int32 | Read / Write |

**Modbus TCP — port 502, Unit ID 1, holding registers 0–14**

| Reg | Data | Reg | Data |
|---|---|---|---|
| 0 | Temperature × 10 | 8 | Alarm mask |
| 1 | Humidity × 10 | 9 / 10 | Slave 1 / Slave 2 online |
| 2 | Setpoint × 10 | 11 | Fan mode (0 AUTO, 1 ON, 2 OFF) — writable |
| 3 | Potentiometer | 12 | Manual speed 0–100 — writable |
| 4 | Fan % | 13 | Buzzer mode (0 AUTO, 1 ON, 2 OFF) — writable |
| 5 / 6 | Tray / Tray counter | 14 | Data fresh |
| 7 | Buzzer | | |

</details>

## Results

| Telegram alerts | Telegram commands | Daily report (text + chart) |
|---|---|---|
| <img src="media/screenshots/telegram-alarm-sequence.jpg" width="230"> | <img src="media/screenshots/telegram-commands.jpg" width="230"> | <img src="media/screenshots/daily-report.jpg" width="420"> |

| OPC UA client (opcua-commander) | Modbus TCP client (QModMaster) |
|---|---|
| <img src="media/screenshots/opcua-client.jpg" width="460"> | <img src="media/screenshots/modbus-tcp-client.jpg" width="380"> |

Control check (master serial monitor): with a tray inside, T = 24.3 °C and setpoint 22.6 °C gave **42 %** (25 × 1.7); T = 24.6 °C and setpoint 22.5 °C gave **52 %**; lowering the setpoint to 15.6 °C raised alarm 1, the buzzer and **100 %**.

## Fault tests

| Test | Action | Observed behaviour |
|---|---|---|
| Node disconnected | Unplug the B line of slave 1 with a tray inside | Slave 1 offline, slave 2 still online, fan to **100 % (fail-safe)**, Telegram alert, normalized on reconnection |
| Loss of communication | Power off the master | 18:15:01 watchdog (15 s without data) · 18:15:04 MQTT Last Will `offline` · 18:16:52 `online` · 18:16:56 telemetry restored |
| Finding: bus lock-up | Unpower the UNO R4 | Its MAX485 stayed powered from the rail with DE/RE floating and jammed the bus for both slaves. Fix: 10 kΩ pull-down from DE/RE to GND |

<p align="center"><img src="media/screenshots/fault-slave-disconnected-safe-mode.jpg" width="720" alt="Fail-safe mode with slave 1 offline"></p>

## Repository structure

```
IIoT-Food-Dryer-SCADA/
├── firmware/
│   ├── maestro_atmega328p_secado/   Modbus RTU master + control logic (ATmega328P)
│   ├── maestro_esp8266_secado/      WiFi / MQTT gateway (ESP8266)
│   ├── esclavo1_r4_secado/          Slave 1: DHT11, potentiometer, buzzer (UNO R4 WiFi)
│   ├── esclavo2_mega_secado/        Slave 2: FC-51, PWM fan (Mega 2560)
│   └── pruebas/                     Local PWM / FC-51 test
├── scada/
│   ├── node-red/flows_camara_secado.json   Full Node-RED flow (4 tabs)
│   └── windows/                     mosquitto.conf, firewall setup and one-click start (INICIAR_TODO.bat)
├── docs/
│   ├── Informe_Camara_Secado_IIoT.pdf      Full report (Spanish): theory, design, results, manuals
│   ├── diagrams/                    Architecture, communication config, protocol and register maps
│   └── web/index.html               Interactive explainer: protocols, frame builder, signal path
└── media/                           Photos and screenshots
```

## Getting started

1. **Firmware.** In Arduino IDE install the boards *Arduino AVR*, *Arduino UNO R4* and *esp8266 3.1.2*, and the libraries *DHT sensor library*, *Adafruit Unified Sensor*, *PubSubClient* and *ArduinoJson 7*.
   In `maestro_esp8266_secado.ino` set `WIFI_SSID`, `WIFI_PASS` and `MQTT_HOST` (your PC's IPv4).
2. **Upload.** Slave 1 → *Arduino UNO R4 WiFi*; slave 2 → *Arduino Mega 2560*; ATmega328P → *Arduino Uno* with DIP 3-4 ON; ESP8266 → *Generic ESP8266 Module* with DIP 5-6-7 ON. Run with DIP 1-2 ON.
3. **PC.** Install Mosquitto 2, Node.js 22, Node-RED and `node-red-dashboard`. Run `scada/windows/1_configurar_una_vez_COMO_ADMINISTRADOR.bat` once as administrator, then import `scada/node-red/flows_camara_secado.json` and deploy (node-opcua and modbus-serial install automatically; `functionExternalModules` must be `true`).
4. **Telegram.** Create a bot with @BotFather, paste the token in the *Configuración general* node (`tgToken`), deploy and send `/start` to the bot.
5. **Run.** Power the Mega first (it feeds the 5 V rail), then the R4 and the master, and run `INICIAR_TODO.bat`. HMI: `http://localhost:1880/ui` · Report: `http://localhost:1880/reporte` · OPC UA: `opc.tcp://localhost:4840/UA/CamaraSecado` · Modbus TCP: `127.0.0.1:502`, Unit ID 1.

The step-by-step programmer's and user's manuals are in the [report](docs/Informe_Camara_Secado_IIoT.pdf) (sections 15 and 16).

## Lessons learned

- **On a half-duplex bus, timing matters as much as the bytes.** A 20 ms silence before every master frame was needed so writes were not merged with the noise a slave picks up while its receiver is disabled.
- **An unpowered node can take the whole RS-485 bus down** if its transceiver stays powered with floating control lines; pull-downs on DE/RE (and fail-safe biasing on A/B) prevent it.
- **Keep control on the controller.** The SCADA, OPC UA and Modbus TCP only change modes; the control loop and the fail-safe keep running without the network.
- **Detect communication loss in two independent ways** (MQTT Last Will and a data watchdog) so an alert is raised even if one mechanism fails.

## Author

**Julio Isaac Guzmán** — Mechatronics Engineering, Universidad Autónoma de Bucaramanga (UNAB), Colombia.
GitHub: [@jisaacguzmanm](https://github.com/jisaacguzmanm)

## License

Released under the [MIT License](LICENSE).
