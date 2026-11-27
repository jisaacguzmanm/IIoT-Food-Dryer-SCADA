/*
   PROYECTO FINAL - CAMARA DE SECADO DE ALIMENTOS
   MAESTRO (parte 1 de 2) - ATmega328P de la placa UNO R3 + WiFi (ATmega328P + ESP8266)
   Maestro Modbus RTU del bus RS485 y CONTROLADOR del proceso.

   QUE HACE (cada 1 s)
     1. Lee el esclavo 1 (UNO R4, ID 1): temperatura, humedad, buzzer, consigna, potenciometro, estado DHT11.
     2. Lee el esclavo 2 (Mega, ID 2): bandeja presente, velocidad del ventilador, contador de bandejas.
     3. Calcula las alarmas y la logica de control, y escribe el buzzer (HR2 de ID 1) y la
        velocidad del ventilador (HR1 de ID 2) cuando cambian.
     4. Envia el estado al ESP8266 por el UART interno ($T) y recibe de el los modos ($M).

   LOGICA DE CONTROL (variable de proceso = temperatura de la camara)
     Condicion de operacion: el ventilador solo regula si HAY BANDEJA en la camara.
     Ventilador en AUTO:
        - sin bandeja                        -> 0 %
        - con bandeja: control proporcional  -> vel = KP x (T - consigna), limitado a 0-100 %
        - con humedad >= H_VENTILAR          -> al menos VEL_HUMEDAD % (extraer humedad)
        - MODO SEGURO: si el esclavo 1 no responde o el DHT11 da dato invalido y hay bandeja -> 100 %
     Buzzer en AUTO: suena si hay sobretemperatura, humedad alta, dato invalido o el esclavo 2 cae.
     ON / OFF: forzados desde el HMI. En ON el ventilador usa la velocidad manual del HMI.

   ALARMAS (mascara de bits enviada en la telemetria)
     1 = sobretemperatura (T >= consigna + DELTA_ALARMA)   2 = humedad alta (H >= H_ALARMA)
     4 = esclavo 1 sin respuesta                           8 = esclavo 2 sin respuesta
    16 = dato invalido del DHT11

   CABLEADO (MAX485: RO RE DE DI | VCC B A GND)
     RO -> D10 | DI -> D11 | RE y DE unidos -> D8 | VCC -> riel +5V | GND -> riel GND
     Pines 0 y 1: enlace interno con el ESP8266 (no conectar nada). GND -> riel GND. 5V NO va al riel.

   DIP: subir y Monitor Serie (9600) -> 3 y 4 en ON | funcionar con el ESP8266 -> 1 y 2 en ON
   IDE: placa "Arduino Uno".

   ENLACE CON EL ESP8266 (9600 8N1, checksum XOR en hexadecimal entre $ y *)
     ATmega -> ESP: $T,o1,t10,h10,bz,sp10,pot,dht,o2,obj,fan,cnt,m1,m2,vman,alarma*CS
     ESP -> ATmega: $M,m1,m2,vman*CS        modo: 0 = AUTO | 1 = ON | 2 = OFF ; vman 0-100 %
*/

#include <SoftwareSerial.h>
#include <stdio.h>
#include <string.h>

// ================= CONFIGURACION DEL PROCESO =================
const int KP            = 25;      // % de ventilador por cada grado sobre la consigna
const int DELTA_ALARMA  = 30;      // x10: alarma de sobretemperatura a 3,0 C sobre la consigna
const int H_VENTILAR    = 700;     // x10: con 70 % de humedad o mas, ventilar al menos VEL_HUMEDAD
const int VEL_HUMEDAD   = 60;      // %
const int H_ALARMA      = 800;     // x10: alarma de humedad alta con 80 % o mas
#define TEXTO_MONITOR 1
const uint32_t PERIODO_MS      = 1000;
const uint32_t TIMEOUT_RESP_MS = 150;
const uint8_t  FALLOS_OFFLINE  = 3;
// =============================================================

SoftwareSerial rs(10, 11);               // RX = D10 (RO) | TX = D11 (DI)
const uint8_t DE_RE = 8;
const uint8_t LED   = 13;

enum { AUTO = 0, ON = 1, OFF = 2 };
const char* NOMBRE_MODO[] = {"AUTO", "ON", "OFF"};
enum { AL_TEMP = 1, AL_HUM = 2, AL_S1 = 4, AL_S2 = 8, AL_DATO = 16 };

struct Esclavo1 { bool online; uint8_t fallos; int16_t t, h; uint8_t bz; int16_t sp, pot; uint8_t dht; }
  s1 = {false, 0, 0, 0, 0, 250, 0, 1};
struct Esclavo2 { bool online; uint8_t fallos; uint8_t obj, fan; int16_t cnt; }
  s2 = {false, 0, 0, 0, 0};
uint8_t modo1 = AUTO, modo2 = AUTO, velManual = 100;
uint8_t alarma = 0;
uint32_t tCiclo = 0;


// ---------------- CRC MODBUS ----------------
uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int b = 0; b < 8; b++) c = (c & 1) ? (c >> 1) ^ 0xA001 : (c >> 1);
  }
  return c;
}

// ---------------- RS485 ----------------
void enviarTrama(uint8_t* b, size_t n) {
  uint16_t c = crc16(b, n);
  b[n] = c & 0xFF;
  b[n + 1] = c >> 8;
  delay(20);                             // silencio entre tramas: el esclavo que acaba de responder
                                         // junta basura en su RX durante 5 ms; la orden debe llegar despues
  while (rs.available()) rs.read();
  digitalWrite(DE_RE, HIGH);
  delay(1);
  rs.write(b, n + 2);
  delayMicroseconds(500);
  digitalWrite(DE_RE, LOW);
}

size_t recibir(uint8_t* r, size_t esperado) {
  size_t n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < TIMEOUT_RESP_MS && n < esperado) {
    if (rs.available()) r[n++] = rs.read();
  }
  return n;
}

bool crcOk(const uint8_t* r, size_t n) {
  uint16_t c = crc16(r, n - 2);
  return r[n - 2] == (c & 0xFF) && r[n - 1] == (c >> 8);
}

// Funcion 03: leer "cant" registros desde "dir"
bool modbusLeer(uint8_t id, uint16_t dir, uint8_t cant, int16_t* out) {
  uint8_t q[8] = {id, 3, (uint8_t)(dir >> 8), (uint8_t)dir, 0, cant};
  enviarTrama(q, 6);
  uint8_t r[32];
  size_t esperado = 5 + 2 * cant;
  if (esperado > sizeof(r)) return false;
  if (recibir(r, esperado) != esperado) return false;
  if (r[0] != id || r[1] != 3 || r[2] != 2 * cant || !crcOk(r, esperado)) return false;
  for (uint8_t i = 0; i < cant; i++) out[i] = (int16_t)((r[3 + 2 * i] << 8) | r[4 + 2 * i]);
  return true;
}

// Funcion 06: escribir un registro (el esclavo responde con el eco)
bool modbusEscribir(uint8_t id, uint16_t dir, uint16_t valor) {
  uint8_t q[8] = {id, 6, (uint8_t)(dir >> 8), (uint8_t)dir, (uint8_t)(valor >> 8), (uint8_t)valor};
  enviarTrama(q, 6);
  uint8_t r[8];
  if (recibir(r, 8) != 8) return false;
  return r[0] == id && r[1] == 6 && crcOk(r, 8);
}


// ---------------- LECTURA DE ESCLAVOS ----------------
void leerEsclavo1() {
  int16_t v[6];
  if (modbusLeer(1, 0, 6, v)) {
    s1.online = true; s1.fallos = 0;
    s1.t = v[0]; s1.h = v[1]; s1.bz = v[2] ? 1 : 0; s1.sp = v[3]; s1.pot = v[4]; s1.dht = v[5] ? 1 : 0;
  } else {
    if (s1.fallos < 255) s1.fallos++;
    if (s1.fallos >= FALLOS_OFFLINE) s1.online = false;
  }
}

void leerEsclavo2() {
  int16_t v[3];
  if (modbusLeer(2, 0, 3, v)) {
    s2.online = true; s2.fallos = 0;
    s2.obj = v[0] ? 1 : 0; s2.fan = (uint8_t)constrain(v[1], 0, 100); s2.cnt = v[2];
  } else {
    if (s2.fallos < 255) s2.fallos++;
    if (s2.fallos >= FALLOS_OFFLINE) s2.online = false;
  }
}

// ---------------- ALARMAS Y LOGICA DE CONTROL ----------------
bool datoValido() {
  return s1.online && s1.dht && s1.t >= 0 && s1.t <= 500 && s1.h >= 50 && s1.h <= 950;
}

void calcularAlarmas() {
  alarma = 0;
  if (!s1.online) alarma |= AL_S1;
  if (!s2.online) alarma |= AL_S2;
  if (s1.online && !datoValido()) alarma |= AL_DATO;
  if (datoValido()) {
    if (s1.t >= s1.sp + DELTA_ALARMA) alarma |= AL_TEMP;
    if (s1.h >= H_ALARMA) alarma |= AL_HUM;
  }
}

uint8_t velocidadAuto() {
  if (!s2.obj) return 0;                                  // condicion de operacion: sin bandeja no se ventila
  if (!datoValido()) return 100;                          // modo seguro: sin medicion confiable
  long v = (long)KP * (s1.t - s1.sp) / 10;                // control proporcional (t y sp en decimas)
  if (v < 0) v = 0;
  if (v > 100) v = 100;
  if (s1.h >= H_VENTILAR && v < VEL_HUMEDAD) v = VEL_HUMEDAD;
  return (uint8_t)v;
}

void controlar() {
  // ventilador (esclavo 2, HR1)
  if (s2.online) {
    uint8_t deseada = (modo2 == ON) ? velManual : (modo2 == OFF) ? 0 : velocidadAuto();
    if (deseada != s2.fan && modbusEscribir(2, 1, deseada)) s2.fan = deseada;
  }
  // buzzer (esclavo 1, HR2)
  if (s1.online) {
    bool alarmaSonora = alarma & (AL_TEMP | AL_HUM | AL_S2 | AL_DATO);
    uint8_t deseado = (modo1 == ON) ? 1 : (modo1 == OFF) ? 0 : (alarmaSonora ? 1 : 0);
    if (deseado != s1.bz && modbusEscribir(1, 2, deseado)) s1.bz = deseado;
  }
}


// ---------------- ENLACE CON EL ESP8266 ----------------
uint8_t xorCS(const char* s) { uint8_t c = 0; while (*s) c ^= (uint8_t)*s++; return c; }

void enviarTelemetria() {
  char cuerpo[110];
  snprintf(cuerpo, sizeof(cuerpo), "T,%u,%d,%d,%u,%d,%d,%u,%u,%u,%u,%d,%u,%u,%u,%u",
           s1.online, s1.t, s1.h, s1.bz, s1.sp, s1.pot, s1.dht,
           s2.online, s2.obj, s2.fan, s2.cnt,
           modo1, modo2, velManual, alarma);
  char linea[124];
  snprintf(linea, sizeof(linea), "$%s*%02X", cuerpo, xorCS(cuerpo));
  Serial.println(linea);
}

void imprimirTexto() {
#if TEXTO_MONITOR
  char l[160];
  snprintf(l, sizeof(l),
           "S1[%s] T=%d.%d H=%d.%d SP=%d.%d POT=%d DHT=%s BZ=%u(%s) | S2[%s] BANDEJA=%s FAN=%u%%(%s) N=%d | ALARMA=%u",
           s1.online ? "ok" : "OFF", s1.t / 10, abs(s1.t % 10), s1.h / 10, s1.h % 10, s1.sp / 10, s1.sp % 10, s1.pot,
           s1.dht ? "ok" : "FALLA", s1.bz, NOMBRE_MODO[modo1],
           s2.online ? "ok" : "OFF", s2.obj ? "si" : "no", s2.fan, NOMBRE_MODO[modo2], s2.cnt, alarma);
  Serial.println(l);
#endif
}

void procesarLinea(char* l) {
  if (l[0] != '$') return;
  char* ast = strchr(l, '*');
  if (!ast) return;
  *ast = '\0';
  unsigned cs = 0;
  if (sscanf(ast + 1, "%2x", &cs) != 1 || cs != xorCS(l + 1)) return;
  unsigned a, b, v;
  if (sscanf(l + 1, "M,%u,%u,%u", &a, &b, &v) == 3 && a <= 2 && b <= 2 && v <= 100) {
    modo1 = a; modo2 = b; velManual = v;
  }
}

void leerESP() {
  static char buf[40];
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


// ---------------- SETUP Y LOOP ----------------
void setup() {
  Serial.begin(9600);
  pinMode(DE_RE, OUTPUT);
  digitalWrite(DE_RE, LOW);
  pinMode(LED, OUTPUT);
  rs.begin(9600);
#if TEXTO_MONITOR
  Serial.println();
  Serial.println(F("=== CAMARA DE SECADO - MAESTRO ATmega328P | Modbus RTU 9600 ==="));
  Serial.println(F("S1 = UNO R4 (DHT11, buzzer, consigna) | S2 = Mega (FC-51, ventilador PWM)"));
#endif
}

void loop() {
  leerESP();
  if (millis() - tCiclo >= PERIODO_MS) {
    tCiclo = millis();
    leerEsclavo1();
    leerESP();
    delay(10);
    leerEsclavo2();
    calcularAlarmas();
    controlar();
    digitalWrite(LED, (s1.online && s2.online) ? HIGH : LOW);
    enviarTelemetria();
    imprimirTexto();
  }
}
