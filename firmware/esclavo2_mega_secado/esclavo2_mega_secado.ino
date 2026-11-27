/*
   PROYECTO FINAL - CAMARA DE SECADO DE ALIMENTOS
   ESCLAVO 2 - ARDUINO MEGA 2560  |  Modbus RTU ID 2, 9600 baudios 8N1

   PAPEL EN EL PROCESO
     Detecta si hay una bandeja de producto dentro de la camara (FC-51), cuenta las
     bandejas que ingresan y mueve el ventilador de extraccion con velocidad variable.
     El maestro decide la velocidad y la escribe en HR1.

   CABLEADO (+5V = riel rojo alimentado por el pin 5V de ESTE Mega | GND = riel azul comun)
     FC-51      : OUT -> D2 | VCC -> +5V | GND -> GND      ENTRADA DIGITAL (LOW = bandeja)
     Ventilador VN-241 (5 V, 100 mA) con transistor 2N2222   SALIDA ANALOGA (PWM)
                  D6 -> 1 kOhm -> BASE | EMISOR -> GND | COLECTOR -> cable negro (-)
                  cable rojo (+) -> +5V | diodo 1N4007 en paralelo, franja hacia +5V
                  D6 es pin PWM: analogWrite(0-255) fija la velocidad del ventilador.
     MAX485 (RO RE DE DI | VCC B A GND), Serial1 de hardware:
        RO -> 19 (RX1) | DI -> 18 (TX1) | RE y DE unidos -> 8 | VCC -> +5V | GND -> GND
     5V de este Mega -> riel +5V (unica fuente del riel) | GND -> riel GND

   REGISTROS MODBUS (holding)
     HR0 = bandeja presente 0/1          (solo lectura)
     HR1 = velocidad del ventilador 0-100 %  (lectura y escritura: la escribe el maestro)
     HR2 = contador de bandejas ingresadas (solo lectura; cuenta cada llegada de bandeja)

   SEGURIDAD: si el maestro no consulta en 10 s, el ventilador se detiene.
   IDE: placa "Arduino Mega or Mega 2560". MONITOR SERIE: 9600 baudios.
*/

#include <string.h>

// ================= CONFIGURACION =================
#define ID 2
#define USE_FAKE_SENSOR_DATA 0          // 1 = bandeja simulada (10 s si / 10 s no) para probar el bus
#define DEBUG 1
#define IR_ACTIVO_EN_LOW 1              // FC-51: LOW = objeto
const uint8_t PWM_MINIMO = 35;          // % minimo con que el ventilador arranca; por debajo se apaga
const uint32_t ARRANQUE_MS = 300;       // impulso a 100 % al arrancar desde parado
const uint32_t TIMEOUT_MAESTRO_MS = 10000;
// =================================================

#define rs Serial1
const uint8_t SENSOR_IR = 2;
const uint8_t FAN       = 6;            // pin PWM
const uint8_t DE_RE     = 8;

#define NREG 3
int16_t reg[NREG] = {0, 0, 0};          // HR0 bandeja | HR1 velocidad % | HR2 contador

uint32_t tUltimaConsulta = 0, tMuestra = 0, tArranque = 0;
uint8_t cuentaEstable = 0;
bool lecturaPrev = false;
uint8_t pwmAplicado = 0;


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

// ---------------- SALIDA ANALOGA: ventilador por PWM ----------------
void aplicarVentilador() {
  uint8_t pct = constrain(reg[1], 0, 100);
  if (pct > 0 && pct < PWM_MINIMO) pct = PWM_MINIMO;         // por debajo de ~35 % el motor no gira
  if (pct > 0 && pwmAplicado == 0) tArranque = millis();      // arranque desde parado: impulso
  pwmAplicado = pct;
}

void actualizarPwm() {
  uint8_t pct = pwmAplicado;
  if (pct > 0 && millis() - tArranque < ARRANQUE_MS) pct = 100;
  analogWrite(FAN, (uint16_t)pct * 255 / 100);
}

// ---------------- ENTRADA DIGITAL: FC-51 con antirrebote y contador ----------------
bool leerIR() {
#if USE_FAKE_SENSOR_DATA
  return ((millis() / 10000) % 2) == 1;
#else
  int e = digitalRead(SENSOR_IR);
#if IR_ACTIVO_EN_LOW
  return e == LOW;
#else
  return e == HIGH;
#endif
#endif
}

void actualizarSensor() {                      // cada 10 ms; cambia tras 3 lecturas iguales (30 ms)
  if (millis() - tMuestra < 10) return;
  tMuestra = millis();
  bool ahora = leerIR();
  if (ahora == lecturaPrev) { if (cuentaEstable < 3) cuentaEstable++; }
  else { lecturaPrev = ahora; cuentaEstable = 0; }
  if (cuentaEstable >= 3 && reg[0] != (int16_t)ahora) {
    reg[0] = ahora;
    if (ahora) reg[2]++;                        // llega una bandeja: se cuenta
#if DEBUG
    Serial.print(ahora ? "FC-51: BANDEJA DETECTADA | bandejas = " : "FC-51: camara sin bandeja | bandejas = ");
    Serial.println(reg[2]);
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

  if (f == 3 && v >= 1 && v <= NREG && a + v <= NREG) {
    r[0] = ID; r[1] = 3; r[2] = v * 2;
    for (uint8_t i = 0; i < v; i++) {
      r[3 + 2 * i] = reg[a + i] >> 8;
      r[4 + 2 * i] = reg[a + i] & 0xFF;
    }
    enviar(r, 3 + 2 * v);
  }
  else if (f == 6 && a == 1 && v <= 100) {                         // escribir velocidad (HR1)
    if ((int16_t)v != reg[1]) {
#if DEBUG
      Serial.print("Orden del maestro: ventilador al "); Serial.print(v); Serial.println(" %");
#endif
    }
    reg[1] = v;
    aplicarVentilador();
    memcpy(r, b, 6);
    enviar(r, 6);
  }
  else {
    r[0] = ID; r[1] = f | 0x80; r[2] = (f == 6) ? 3 : 2;            // 3 = valor ilegal, 2 = direccion ilegal
    enviar(r, 3);
  }
}

// ---------------- SETUP ----------------
void setup() {
  Serial.begin(9600);
  pinMode(SENSOR_IR, INPUT);
  pinMode(FAN, OUTPUT);
  analogWrite(FAN, 0);
  pinMode(DE_RE, OUTPUT); digitalWrite(DE_RE, LOW);
  rs.begin(9600);
#if DEBUG
  Serial.println();
  Serial.println("=== CAMARA DE SECADO - ESCLAVO 2 - MEGA 2560 | Modbus ID 2 ===");
  Serial.println("FC-51 (D2) | ventilador PWM por 2N2222 (D6) | RS485 Serial1 (18/19), DE/RE 8");
#endif
  tUltimaConsulta = millis();
}

// ---------------- LOOP ----------------
void loop() {
  uint8_t b[32];
  size_t n = 0;
  if (rs.available()) {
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

  actualizarSensor();

  if (reg[1] && millis() - tUltimaConsulta > TIMEOUT_MAESTRO_MS) {
    reg[1] = 0;
    aplicarVentilador();
#if DEBUG
    Serial.println("Sin consultas del maestro: ventilador detenido por seguridad");
#endif
  }
  actualizarPwm();
}
