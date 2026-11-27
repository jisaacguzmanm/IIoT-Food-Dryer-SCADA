/*
   PROYECTO FINAL - CAMARA DE SECADO DE ALIMENTOS
   MAESTRO (parte 2 de 2) - ESP8266 integrado de la placa UNO R3 + WiFi
   PASARELA WiFi / MQTT: lleva los datos del ATmega328P al broker y trae los comandos del HMI.

   TOPICOS MQTT (base secado/camara1)
     status     <- "online" retenido / "offline" (ultima voluntad)
     telemetry  <- JSON cada 1 s (lo leen Node-RED: HMI, historial, Telegram, OPC UA y Modbus TCP)
     cmd/s1     -> ON | OFF | AUTO      buzzer (alarma) del esclavo 1
     cmd/s2     -> ON | OFF | AUTO      ventilador del esclavo 2
     cmd/vel    -> 0 a 100              velocidad manual del ventilador (se usa en modo ON)
     ack        <- {"cmd":"s2","value":"ON","mode":"MANUAL"} cuando el ATmega confirma

   IDE: "Generic ESP8266 Module", Flash Size 4MB (FS:2MB OTA:~1019KB).
   Librerias: PubSubClient (Nick O'Leary) y ArduinoJson 7.x (Benoit Blanchon).
   DIP: subir -> 5, 6 y 7 en ON | funcionar -> 1 y 2 en ON (y RESET).
   LED azul: parpadeo rapido = buscando WiFi | lento = buscando broker | fijo = todo bien.
*/

#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ================= CONFIGURACION =================
const char* WIFI_SSID = "TU_RED_WIFI";      // nombre de la red WiFi (2,4 GHz)
const char* WIFI_PASS = "TU_CLAVE_WIFI";    // clave de la red WiFi
const char* MQTT_HOST = "192.168.1.100";      // IP del computador (ipconfig): CAMBIALA si cambia
const uint16_t MQTT_PORT = 1883;
const char* CLIENT_ID = "secado-maestro-esp8266";
#define USAR_SERIAL_SWAP 0
// =================================================

#define BASE "secado/camara1"
const uint32_t SIN_ATMEGA_MS = 5000;

WiFiClient net;
PubSubClient mqtt(net);

enum { AUTO = 0, ON = 1, OFF = 2 };
const char* NOMBRE_MODO[] = {"AUTO", "ON", "OFF"};

// Ultimos datos recibidos del ATmega (16 campos de la trama $T)
struct Datos {
  int o1, t, h, bz, sp, pot, dht, o2, obj, fan, cnt, m1, m2, vman, alarma;
} d = {0, 0, 0, 0, 250, 0, 1, 0, 0, 0, 0, AUTO, AUTO, 100, 0};
uint32_t tUltDatos = 0;
bool hayDatos = false;

uint8_t pedido1 = AUTO, pedido2 = AUTO, pedidoVel = 100;
bool modosSincronizados = false;
bool pend1 = false, pend2 = false, pendVel = false;
uint32_t tModos = 0, tTelSinDatos = 0, tMqtt = 0, tWifi = 0;


// ---------------- WIFI ----------------
void wifiConfigInicial() {
  ESP.eraseConfig();
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF); delay(300);
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.setPhyMode(WIFI_PHY_MODE_11G);
  WiFi.setOutputPower(10);
  WiFi.setAutoReconnect(false);
}

void wifiBegin() {
  int n = WiFi.scanNetworks();
  int canal = 0; uint8_t bssid[6]; bool vista = false;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == WIFI_SSID) { vista = true; canal = WiFi.channel(i); memcpy(bssid, WiFi.BSSID(i), 6); break; }
  }
  WiFi.disconnect(); delay(200);
  if (vista) WiFi.begin(WIFI_SSID, WIFI_PASS, canal, bssid, true);
  else       WiFi.begin(WIFI_SSID, WIFI_PASS);
}


// ---------------- ENLACE CON EL ATmega ----------------
uint8_t xorCS(const char* s) { uint8_t c = 0; while (*s) c ^= (uint8_t)*s++; return c; }

void enviarModos() {
  char cuerpo[24], linea[32];
  snprintf(cuerpo, sizeof(cuerpo), "M,%u,%u,%u", pedido1, pedido2, pedidoVel);
  snprintf(linea, sizeof(linea), "$%s*%02X", cuerpo, xorCS(cuerpo));
  Serial.println(linea);
}

void publicarAck(const char* canal, const char* valor, const char* modo) {
  char j[96];
  snprintf(j, sizeof(j), "{\"cmd\":\"%s\",\"value\":\"%s\",\"mode\":\"%s\"}", canal, valor, modo);
  mqtt.publish(BASE "/ack", j);
}

void publicarTelemetria() {
  bool atmega = hayDatos && (millis() - tUltDatos < SIN_ATMEGA_MS);
  JsonDocument doc;
  doc["atmega"] = atmega;
  JsonObject j1 = doc["s1"].to<JsonObject>();
  j1["online"] = atmega && d.o1;
  if (atmega && d.o1) {
    j1["temp"] = d.t / 10.0; j1["hum"] = d.h / 10.0;
    j1["sp"] = d.sp / 10.0; j1["pot"] = d.pot; j1["dht"] = (bool)d.dht;
  }
  j1["buzzer"] = d.bz;
  j1["mode"] = NOMBRE_MODO[d.m1];
  JsonObject j2 = doc["s2"].to<JsonObject>();
  j2["online"] = atmega && d.o2;
  if (atmega && d.o2) { j2["tray"] = d.obj; j2["count"] = d.cnt; }
  j2["fan"] = d.fan;
  j2["mode"] = NOMBRE_MODO[d.m2];
  j2["vman"] = d.vman;
  doc["alarm"] = atmega ? d.alarma : (4 | 8);    // sin ATmega no se sabe nada de los esclavos
  doc["rssi"] = WiFi.RSSI();
  doc["uptime"] = millis() / 1000;
  char buf[400];
  serializeJson(doc, buf, sizeof(buf));
  mqtt.publish(BASE "/telemetry", buf);
}

void procesarLinea(char* l) {
  if (l[0] != '$') return;
  char* ast = strchr(l, '*');
  if (!ast) return;
  *ast = '\0';
  unsigned cs = 0;
  if (sscanf(ast + 1, "%2x", &cs) != 1 || cs != xorCS(l + 1)) return;
  Datos n;
  if (sscanf(l + 1, "T,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
             &n.o1, &n.t, &n.h, &n.bz, &n.sp, &n.pot, &n.dht,
             &n.o2, &n.obj, &n.fan, &n.cnt, &n.m1, &n.m2, &n.vman, &n.alarma) != 15) return;
  if (n.m1 < 0 || n.m1 > 2 || n.m2 < 0 || n.m2 > 2) return;
  d = n; hayDatos = true; tUltDatos = millis();

  if (!modosSincronizados) {
    pedido1 = d.m1; pedido2 = d.m2; pedidoVel = d.vman; modosSincronizados = true;
  }
  if (pend1 && d.m1 == pedido1) { publicarAck("s1", NOMBRE_MODO[pedido1], pedido1 == AUTO ? "AUTO" : "MANUAL"); pend1 = false; }
  if (pend2 && d.m2 == pedido2) { publicarAck("s2", NOMBRE_MODO[pedido2], pedido2 == AUTO ? "AUTO" : "MANUAL"); pend2 = false; }
  if (pendVel && d.vman == pedidoVel) { char v[8]; snprintf(v, sizeof(v), "%u", pedidoVel); publicarAck("vel", v, "MANUAL"); pendVel = false; }

  if (mqtt.connected()) publicarTelemetria();
}

void leerATmega() {
  static char buf[140];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (n) { buf[n] = '\0'; procesarLinea(buf); n = 0; }
    } else if (c == '$') {
      n = 0; buf[n++] = c;
    } else if (n > 0 && n < sizeof(buf) - 1) {
      buf[n++] = c;
    } else {
      n = 0;
    }
  }
}


// ---------------- MQTT ----------------
void textoPayload(const byte* p, unsigned int len, char* s, size_t max) {
  unsigned k = 0;
  for (unsigned i = 0; i < len && k < max - 1; i++) if (p[i] > ' ') s[k++] = toupper(p[i]);
  s[k] = '\0';
}

int leerModo(const char* s) {
  if (!strcmp(s, "AUTO")) return AUTO;
  if (!strcmp(s, "ON") || !strcmp(s, "1")) return ON;
  if (!strcmp(s, "OFF") || !strcmp(s, "0")) return OFF;
  return -1;
}

void alRecibir(char* topic, byte* payload, unsigned int len) {
  char s[12];
  textoPayload(payload, len, s, sizeof(s));
  if (!strcmp(topic, BASE "/cmd/vel")) {
    int v = atoi(s);
    if (v < 0 || v > 100 || (v == 0 && s[0] != '0')) return;
    pedidoVel = v; pendVel = true;
  } else {
    int m = leerModo(s);
    if (m < 0) return;
    if (!strcmp(topic, BASE "/cmd/s1"))      { pedido1 = m; pend1 = true; }
    else if (!strcmp(topic, BASE "/cmd/s2")) { pedido2 = m; pend2 = true; }
    else return;
  }
  modosSincronizados = true;
  enviarModos();
  tModos = millis();
}

void mqttConectar() {
  if (mqtt.connect(CLIENT_ID, nullptr, nullptr, BASE "/status", 1, true, "offline")) {
    mqtt.publish(BASE "/status", "online", true);
    mqtt.subscribe(BASE "/cmd/#");
  }
}


// ---------------- SETUP Y LOOP ----------------
void setup() {
  Serial.begin(9600);
#if USAR_SERIAL_SWAP
  Serial.swap();
#endif
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  wifiConfigInicial();
  wifiBegin();
  tWifi = millis();
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(alRecibir);
  mqtt.setBufferSize(512);
}

void loop() {
  leerATmega();
  if (WiFi.status() != WL_CONNECTED) {
    digitalWrite(LED_BUILTIN, (millis() / 150) % 2);
    if (millis() - tWifi > 15000) { wifiBegin(); tWifi = millis(); }
  } else if (!mqtt.connected()) {
    digitalWrite(LED_BUILTIN, (millis() / 600) % 2);
    if (millis() - tMqtt > 3000) { tMqtt = millis(); mqttConectar(); }
  } else {
    digitalWrite(LED_BUILTIN, LOW);
    mqtt.loop();
    if (millis() - tUltDatos > SIN_ATMEGA_MS && millis() - tTelSinDatos > 2000) {
      tTelSinDatos = millis();
      publicarTelemetria();
    }
  }
  if (modosSincronizados && millis() - tModos >= 1000) {
    tModos = millis();
    enviarModos();
  }
}
