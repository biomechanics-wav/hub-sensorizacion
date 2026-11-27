// =====================================================================
//  Biomechanics · PRUEBA DE SENSORES · ESP32 USB-C
//
//  Sketch corto para revisar el cableado del kit del taller, sin wifi ni web.
//  Mismos pines y misma lógica de la hoja que taller_garden (1.5):
//    - Suelo capacitivo  AOUT -> GPIO 34 · VCC 3V3 · GND
//    - DHT22             OUT  -> GPIO 25 · + 3V3 · - GND
//    - Hoja (electrodo)       -> GPIO 4 (touch), sin resistencia
//
//  Va en su propia carpeta: el IDE de Arduino junta todos los .ino de una carpeta en un
//  solo programa, así que no puede vivir dentro de taller_garden/.
//  Librerías: DHT sensor library + Adafruit Unified Sensor. Placa: "ESP32 Dev Module".
//  Monitor Serie a 115200. Teclas: b recalibrar la hoja · + / - sensibilidad del toque
//
//  Al terminar la prueba, vuelve a cargar taller_garden.
// =====================================================================

#include <DHT.h>

#define PIN_SOIL  34
#define PIN_DHT   25
#define PIN_LEAF   4
#define SOIL_SECO   2800   // sensor al aire (mismo valor por defecto que taller_garden)
#define SOIL_MOJADO 1200   // sensor en agua
#define CALIB_MS    2500
#define TOUCH_STUCK_MS 8000
// señal de la hoja en los cientos: más ciclos de medición y 4 lecturas sumadas (ver taller_garden)
#define TOUCH_MEASURE  0xFFFF
#define TOUCH_SLEEP    0x1000
#define TOUCH_MUESTRAS 4
// tocada bajo basal × 0.70 (5 seguidas), suelta sobre basal × 0.80 (5 seguidas). + / - lo cambian.

DHT dht(PIN_DHT, DHT22);

// hoja: igual que leerHoja() de taller_garden / monstera1_garden
float raw = 0, base = -1, touchRatio = 0.70f;
bool touched = false;
uint8_t onCnt = 0, offCnt = 0;
unsigned long since = 0, calibUntil = 0;
double calSum = 0; uint32_t calN = 0, toques = 0;

void calibrar() {
  calibUntil = millis() + CALIB_MS; if (!calibUntil) calibUntil = 1;
  calSum = 0; calN = 0;
  Serial.println("[hoja] calibrando: NO toques la planta 2,5 s...");
}

void leerHoja() {
  uint32_t r = 0;
  for (int i = 0; i < TOUCH_MUESTRAS; i++) r += touchRead(PIN_LEAF);
  raw = raw == 0 ? r : raw * 0.6f + r * 0.4f;
  if (calibUntil) {
    calSum += raw; calN++; touched = false; onCnt = 0;
    if ((long)(millis() - calibUntil) >= 0) {
      calibUntil = 0;
      base = calN ? calSum / calN : -1;
      Serial.printf("[hoja] basal %.0f · toque bajo %.0f\n", base, base * touchRatio);
    }
    return;
  }
  if (base <= 0) return;
  bool below = raw < base * touchRatio;
  bool above = raw > base * min(0.97f, touchRatio + 0.10f);
  if (below) { offCnt = 0; if (onCnt < 255) onCnt++; } else onCnt = 0;
  if (above) { if (offCnt < 255) offCnt++; } else offCnt = 0;
  if (!touched && onCnt >= 5) { touched = true; since = millis(); toques++; Serial.printf("[hoja] TOCADA %lu  (señal %.0f / basal %.0f)\n", (unsigned long)toques, raw, base); }
  if (touched && offCnt >= 5) { touched = false; Serial.println("[hoja] no tocada"); }
  if (touched && millis() - since > TOUCH_STUCK_MS) { Serial.printf("[hoja] 8 s tocando: nuevo basal %.0f\n", raw); base = raw; touched = false; onCnt = 0; }
  if (!touched && above) { float k = raw > base * 1.1f ? 0.05f : 0.005f; base = base * (1 - k) + raw * k; }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  dht.begin();
  touchSetCycles(TOUCH_MEASURE, TOUCH_SLEEP);
  Serial.println();
  Serial.println("=== Biomechanics · prueba de sensores ===");
  Serial.println("suelo GPIO 34 · DHT22 GPIO 25 · hoja GPIO 4 · teclas: b recalibrar · + / - sensibilidad");
  calibrar();
}

void loop() {
  static unsigned long tHoja = 0, tPrint = 0;
  unsigned long now = millis();

  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'b') calibrar();
    else if (c == '+' || c == '-') {
      touchRatio = constrain(touchRatio + (c == '+' ? 0.02f : -0.02f), 0.5f, 0.98f);
      Serial.printf("[hoja] toque = lectura bajo %.0f%% del basal\n", touchRatio * 100);
    }
  }

  if (now - tHoja >= 50) { tHoja = now; leerHoja(); }

  if (now - tPrint >= 2000) {   // un resumen cada 2 s (el DHT22 no da más rápido)
    tPrint = now;
    int s = analogRead(PIN_SOIL);
    float pct = constrain((SOIL_SECO - s) / (float)(SOIL_SECO - SOIL_MOJADO), 0.0f, 1.0f) * 100;
    float t = dht.readTemperature(), h = dht.readHumidity();

    Serial.println("-----------------------------------------");
    if (s < 50 || s > 4050) Serial.printf("suelo  SIN SEÑAL (crudo %d): revisa AOUT en 34, VCC en 3V3 y GND\n", s);
    else Serial.printf("suelo  %3.0f %%   (crudo %d · al aire ~%d, en agua ~%d)\n", pct, s, SOIL_SECO, SOIL_MOJADO);

    if (isnan(t) || isnan(h)) Serial.println("aire   SIN LECTURA: revisa OUT en 25, + en 3V3 y - en GND");
    else Serial.printf("aire   %.1f °C · %.0f %%\n", t, h);

    if (raw < 20) Serial.printf("hoja   SIN SEÑAL (señal %.0f): el cable del 4 puede estar tocando GND\n", raw);
    else if (calibUntil) Serial.printf("hoja   calibrando... (lectura %.0f)\n", raw);
    else Serial.printf("hoja   señal %.0f · basal %.0f · tocada bajo %.0f · %s · toques %lu\n",
                       raw, base, base * touchRatio, touched ? "TOCADA" : "no tocada", (unsigned long)toques);
  }
}
