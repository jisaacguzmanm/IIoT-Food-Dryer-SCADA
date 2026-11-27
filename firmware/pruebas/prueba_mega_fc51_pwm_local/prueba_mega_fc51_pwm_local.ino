/*
   PRUEBA LOCAL - ARDUINO MEGA 2560 (sin RS485, sin maestro)
   Verifica el FC-51 y el ventilador con velocidad variable (PWM) antes de armar el bus.

   CABLEADO: igual que el esclavo 2
     FC-51 OUT -> D2 | Ventilador por 2N2222: D6 -> 1 kOhm -> base (diodo 1N4007 en paralelo al ventilador)

   QUE HACE
     - Sin bandeja (FC-51 libre): ventilador detenido.
     - Con la mano o una bandeja frente al FC-51: el ventilador recorre 40 %, 60 %, 80 % y 100 %,
       2 segundos en cada paso, y vuelve a empezar.
   LO QUE DEBES VER (Monitor Serie 9600): "BANDEJA - ventilador al 40 %" ... y el ventilador
   girando cada vez mas rapido. Si no gira en 40 %, sube PWM_MINIMO en el esclavo 2.
   IDE: placa "Arduino Mega or Mega 2560".
*/

const uint8_t SENSOR_IR = 2;
const uint8_t FAN = 6;
const uint8_t PASOS[] = {40, 60, 80, 100};

void setup() {
  Serial.begin(9600);
  pinMode(SENSOR_IR, INPUT);
  pinMode(FAN, OUTPUT);
  analogWrite(FAN, 0);
  Serial.println("PRUEBA LOCAL MEGA: FC-51 + ventilador PWM");
}

void loop() {
  static uint8_t paso = 0;
  static uint32_t t0 = 0;
  static int anterior = -1;
  bool bandeja = digitalRead(SENSOR_IR) == LOW;

  if (!bandeja) {
    analogWrite(FAN, 0);
    if (anterior != 0) { Serial.println("SIN BANDEJA - ventilador detenido"); anterior = 0; }
    paso = 0; t0 = millis();
    return;
  }
  if (millis() - t0 >= 2000 || anterior <= 0) {
    if (anterior > 0) paso = (paso + 1) % 4;
    t0 = millis();
    analogWrite(FAN, PASOS[paso] * 255 / 100);
    Serial.print("BANDEJA - ventilador al "); Serial.print(PASOS[paso]); Serial.println(" %");
    anterior = PASOS[paso];
  }
}
