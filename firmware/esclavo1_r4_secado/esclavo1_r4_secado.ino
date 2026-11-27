/*
   PROYECTO FINAL - CAMARA DE SECADO DE ALIMENTOS
   ESCLAVO 1 - ARDUINO UNO R4 WIFI  |  Modbus RTU ID 1, 9600 baudios 8N1

   PAPEL EN EL PROCESO
     Mide la temperatura y la humedad dentro de la camara (DHT11), lee el punto de
     consigna de temperatura desde el panel local (potenciometro) y acciona la alarma
     sonora (buzzer). El maestro decide cuando suena el buzzer.

   CABLEADO (+5V = riel rojo alimentado por el Mega | GND = riel azul comun)
     DHT11 (modulo 3 pines) : S/DATA -> D4 | + -> +5V | - -> GND
     Buzzer (modulo 3 pines): S -> D6 | centro -> +5V | - -> GND
     Potenciometro 10 kOhm  : terminal A -> +5V | terminal C -> GND | terminal B (cursor) -> A0
                              ENTRADA ANALOGA: consigna de temperatura 15,0 a 35,0 C
     MAX485 (RO RE DE DI | VCC B A GND), Serial1 de hardware:
        RO -> D0 | DI -> D1 | RE y DE unidos -> D8 | VCC -> +5V | GND -> GND
     El GND de esta placa va al riel azul; su pin 5V NO va al riel.

   REGISTROS MODBUS (holding)
     HR0 = temperatura x10          (solo lectura)
     HR1 = humedad x10              (solo lectura)
     HR2 = buzzer 0/1               (lectura y escritura: lo escribe el maestro)
     HR3 = consigna x10 (15,0-35,0) (solo lectura, desde el potenciometro)
     HR4 = potenciometro crudo 0-1023 (solo lectura, valor ADC de A0)
     HR5 = estado del DHT11: 1 = lectura valida, 0 = sensor en falla (dato invalido)

   SEGURIDAD: si el maestro no consulta en 10 s, el buzzer se apaga solo.
   IDE: placa "Arduino UNO R4 WiFi". Librerias: DHT sensor library + Adafruit Unified Sensor.
   MONITOR SERIE: 9600 baudios.
*/

#include <DHT.h>
#include <Adafruit_Sensor.h>
#include <math.h>
#include <string.h>

// ================= CONFIGURACION =================
#define ID 1
#define USE_FAKE_SENSOR_DATA 0          // 1 = temperatura y humedad simuladas (probar solo el bus)
#define DEBUG 1                          // 1 = escribe en el Monitor Serie
const float CONSIGNA_MIN = 15.0;         // potenciometro en un extremo
const float CONSIGNA_MAX = 35.0;         // potenciometro en el otro extremo
const uint32_t PAUSA_MS = 2000;          // silencio entre repeticiones del sonido
const uint32_t TIMEOUT_MAESTRO_MS = 10000;
const uint8_t FALLOS_DHT_MAX = 3;        // lecturas fallidas seguidas para declarar el sensor en falla
// =================================================

#define rs Serial1
#define DHTPIN  4
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

const uint8_t DE_RE = 8;
const uint8_t BUZ   = 6;
const uint8_t POT   = A0;

#define NREG 6
int16_t reg[NREG] = {250, 500, 0, 250, 512, 1};

uint32_t tDht = 0, tPot = 0, tUltimaConsulta = 0, tDebug = 0;
uint8_t fallosDht = 0;
float potFiltrado = 512;


// ---------------- CRC MODBUS ----------------
uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int b = 0; b < 8; b++) c = (c & 1) ? (c >> 1) ^ 0xA001 : (c >> 1);
  }
  return c;
}

// ---------------- ENVIO RS485 ----------------
void enviar(uint8_t* b, size_t n) {
  uint16_t c = crc16(b, n);
  b[n] = c & 0xFF;
  b[n + 1] = c >> 8;
  digitalWrite(DE_RE, HIGH);
  delay(1);
  rs.write(b, n + 2);
  rs.flush();
  delay(2);
  digitalWrite(DE_RE, LOW);
}

// ---------------- BUZZER (sin bloquear) ----------------
// Mientras HR2 = 1 repite: 600 Hz (250 ms) -> 900 Hz (250 ms) -> silencio (PAUSA_MS)
void actualizarBuzzer() {
  static uint8_t fase = 0;
  static uint32_t t0 = 0;
  uint32_t ahora = millis();
  if (!reg[2]) {
    if (fase != 0) { noTone(BUZ); digitalWrite(BUZ, LOW); fase = 0; }
    return;
  }
  switch (fase) {
    case 0: tone(BUZ, 600); t0 = ahora; fase = 1; break;
    case 1: if (ahora - t0 >= 250) { tone(BUZ, 900); t0 = ahora; fase = 2; } break;
    case 2: if (ahora - t0 >= 250) { noTone(BUZ); digitalWrite(BUZ, LOW); t0 = ahora; fase = 3; } break;
    case 3: if (ahora - t0 >= PAUSA_MS) fase = 0; break;
  }
}

// ---------------- ENTRADA ANALOGA: potenciometro de consigna ----------------
void leerPotenciometro() {
  int crudo = analogRead(POT);                       // 0 a 1023 (10 bits, referencia 5 V)
  potFiltrado = potFiltrado * 0.8 + crudo * 0.2;     // filtro para que la consigna no "tiemble"
  int p = (int)(potFiltrado + 0.5);
  float consigna = CONSIGNA_MIN + (CONSIGNA_MAX - CONSIGNA_MIN) * p / 1023.0;
  reg[4] = p;
  reg[3] = (int16_t)round(consigna * 10);
}

// ---------------- DHT11 con validacion ----------------
void leerDht() {
  float t, h;
#if USE_FAKE_SENSOR_DATA
  uint8_t s = (millis() / 1000) % 20;
  t = 22.0 + s * 0.5;  h = 50.0 + s;                 // 22,0-31,5 C y 50-69 %
#else
  h = dht.readHumidity();
  t = dht.readTemperature();
#endif
  bool valido = !isnan(t) && !isnan(h) && t >= 0 && t <= 50 && h >= 5 && h <= 95;   // rango del DHT11
  if (valido) {
    reg[0] = (int16_t)round(t * 10);
    reg[1] = (int16_t)round(h * 10);
    fallosDht = 0;
    reg[5] = 1;
  } else {
    if (fallosDht < 255) fallosDht++;
    if (fallosDht >= FALLOS_DHT_MAX) reg[5] = 0;     // dato invalido: el maestro entra en modo seguro
#if DEBUG
    Serial.println("DHT11: lectura invalida");
#endif
  }
}

// ---------------- ATENDER MODBUS ----------------
void atender(uint8_t* b, size_t n) {
  if (n < 8) return;
  if (b[0] != ID) return;
  uint16_t c = crc16(b, n - 2);
  if (b[n - 2] != (c & 0xFF) || b[n - 1] != (c >> 8)) {
#if DEBUG
    Serial.println("Trama Modbus con CRC incorrecto");
#endif
    return;
  }
  tUltimaConsulta = millis();
  uint8_t f = b[1];
  uint16_t a = (b[2] << 8) | b[3];
  uint16_t v = (b[4] << 8) | b[5];
  uint8_t r[32];

  if (f == 3 && v >= 1 && v <= NREG && a + v <= NREG) {          // leer registros
    r[0] = ID; r[1] = 3; r[2] = v * 2;
    for (uint8_t i = 0; i < v; i++) {
      r[3 + 2 * i] = reg[a + i] >> 8;
      r[4 + 2 * i] = reg[a + i] & 0xFF;
    }
    enviar(r, 3 + 2 * v);
  }
  else if (f == 6 && a == 2) {                                     // escribir buzzer (HR2)
    reg[2] = v ? 1 : 0;
    memcpy(r, b, 6);
    enviar(r, 6);
  }
  else {                                                           // excepcion Modbus
    r[0] = ID; r[1] = f | 0x80; r[2] = 2;
    enviar(r, 3);
  }
}

// ---------------- SETUP ----------------
void setup() {
  Serial.begin(9600);
  delay(1000);
  pinMode(DE_RE, OUTPUT); digitalWrite(DE_RE, LOW);
  pinMode(BUZ, OUTPUT); noTone(BUZ); digitalWrite(BUZ, LOW);
  rs.begin(9600);
  dht.begin();
#if DEBUG
  Serial.println();
  Serial.println("=== CAMARA DE SECADO - ESCLAVO 1 - UNO R4 WIFI | Modbus ID 1 ===");
  Serial.println("DHT11 (D4) | buzzer (D6) | potenciometro de consigna (A0)");
#endif
  for (int i = 0; i < 20; i++) { leerPotenciometro(); delay(5); }
  delay(1500);                                   // el DHT11 necesita tiempo para estabilizarse
  leerDht();
  tDht = tUltimaConsulta = millis();
}

// ---------------- LOOP ----------------
void loop() {
  uint8_t b[32];
  size_t n = 0;
  if (rs.available()) {                          // recibir una trama (fin = 5 ms sin bytes)
    uint32_t last = millis();
    while (millis() - last < 5) {
      if (rs.available()) {
        uint8_t x = rs.read();
        if (n < sizeof(b)) b[n++] = x;
        last = millis();
      }
    }
  }
  if (n >= 8) atender(b, n);
  else if (!rs.available() && millis() - tDht >= 2500) {   // DHT11 solo con el bus libre
    tDht = millis();
    leerDht();
  }

  if (millis() - tPot >= 100) { tPot = millis(); leerPotenciometro(); }

  if (reg[2] && millis() - tUltimaConsulta > TIMEOUT_MAESTRO_MS) {
    reg[2] = 0;
#if DEBUG
    Serial.println("Sin consultas del maestro: buzzer apagado por seguridad");
#endif
  }
  actualizarBuzzer();

#if DEBUG
  if (millis() - tDebug >= 2000) {
    tDebug = millis();
    Serial.print("T="); Serial.print(reg[0] / 10.0, 1);
    Serial.print(" H="); Serial.print(reg[1] / 10.0, 1);
    Serial.print(" SP="); Serial.print(reg[3] / 10.0, 1);
    Serial.print(" POT="); Serial.print(reg[4]);
    Serial.print(" DHT="); Serial.print(reg[5] ? "ok" : "FALLA");
    Serial.print(" BZ="); Serial.println(reg[2]);
  }
#endif
}
