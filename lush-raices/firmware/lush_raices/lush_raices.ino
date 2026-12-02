// =====================================================================
//  Biomechanics × LUSH · RAÍCES DE LUZ  (una placa por planta)
//
//  Firmware único para todas las esquinas. Entre placas solo cambian
//  ESQUINA, CON_DHT y TIRA_POR_USB (más abajo, en «LO ÚNICO QUE CAMBIA»).
//
//  Sale de:
//    monstera2_shiftr  → tira LED, pulsos, limitador de corriente, consola
//    taller_garden     → tacto de alta resolución con histéresis y
//                        conductividad (deriva lenta de la misma señal)
//  Sin internet ni router: las placas se hablan entre ellas por ESP-NOW.
//
//  LA TIRA: entrada (DIN, flechas apuntando hacia arriba) en la planta,
//  punta libre en el techo. LED 0 = planta · último LED = techo.
//
//  QUÉ HACE
//    Reposo      respiración que sube por la manguera. Temperatura → color
//                (fresco turquesa, cálido ámbar). Humedad → lentitud de la
//                respiración y «rocío» (chispas sueltas y lentas).
//                Conductividad de las hojas → corre el color y sube el brillo.
//    Toque       ráfaga de chispas/brillos que sube de la planta al techo.
//                Mientras la mano sigue, sigue saliendo corriente (más fuerte
//                mientras más contacto). Hoja 1 = color de la esquina,
//                hoja 2 = el mismo corrido, las dos a la vez = dorado.
//    Eco         cuando tocan otra planta, a esta esquina le baja una
//                corriente suave desde el techo con el color de esa planta.
//
//  CONEXIONES (ESP32 DevKit 30 pines, USB-C, CH340)
//    Tira WS2812B   DIN (verde) -> D16 (GPIO 16, cable de menos de 20 cm)
//    ENERGÍA, opción A (TIRA_POR_USB 0, recomendada):
//                   ESP32 por su USB-C a un cargador de celular.
//                   Tira 5V (rojo) -> + de la fuente 5 V 10 A · GND (blanco) -> - de la fuente
//                   y GND de la tira también a un GND del ESP32 (tierra común).
//                   El + de la fuente NO va al VIN.
//    ENERGÍA, opción B (TIRA_POR_USB 1, sin fuente, la tira se ve tenue):
//                   ESP32 por USB-C (cargador de 2 A o más)
//                   Tira 5V -> VIN · GND -> GND
//    Hoja 1         D4  (GPIO 4)  -> cable -> caimán -> electrodo ECG en la hoja
//    Hoja 2         D27 (GPIO 27) -> cable -> caimán -> electrodo ECG en otra hoja
//    DHT (solo CON_DHT 1)  + -> 3V3 · OUT -> D25 · - -> GND
//
//  Librerías: FastLED · DHT sensor library + Adafruit Unified Sensor (solo
//  si CON_DHT 1). Placa: «ESP32 Dev Module», core esp32 2.0.17 (el mismo
//  del taller). Monitor Serie a 115200.
//  Consola: b recalibrar tacto · + / - sensibilidad · i info · t pines touch
// =====================================================================

// ============== LO ÚNICO QUE CAMBIA ENTRE PLACAS ==============
#define ESQUINA       1  // 1, 2 o 3 (4 si sumas la manguera de 2 m)
#define CON_DHT       0  // 1 = esta placa tiene el sensor de temperatura y humedad
#define TIRA_POR_USB  0  // 0 = tira con fuente 5 V 10 A · 1 = tira desde el VIN/USB-C del ESP32
// ===============================================================

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_arduino_version.h>
#include <Preferences.h>
#include <FastLED.h>
#if CON_DHT
#include <DHT.h>
#define DHT_TYPE  DHT22   // DHT21 si es el AM2301 de cable (el de la monstera 2)
#endif

#define FW_VERSION "raices 1.2"

// ---------- Pines (los mismos de monstera2) ----------
#define PIN_LED   16
#define PIN_DHT   25
#define N_HOJAS   2
const uint8_t HOJA_PINS[N_HOJAS] = {4, 27};          // T0 y T7

// ---------- Cada esquina ----------
#define N_ESQ 4
const uint8_t METROS[N_ESQ]  = {5, 5, 2, 2};          // largo de la tira de cada esquina (la 3 lleva la corta)
const uint8_t HUE_ESQ[N_ESQ] = {224, 64, 128, 190};   // rosado · lima · turquesa · violeta

#if ESQUINA < 1 || ESQUINA > N_ESQ
#error "ESQUINA tiene que ser 1, 2, 3 o 4"
#endif

// ---------- LEDs ----------
#define LED_PER_M   60
#define N_LEDS_MAX  (LED_PER_M * 5)
#if TIRA_POR_USB
#define MAX_MA      400    // la tira sale del VIN/USB-C: no más de 400 mA o se reinicia la placa
#else
#define MAX_MA      5000   // con fuente 5 V 10 A
#endif
#define LED_BRIGHT  200    // brillo máximo 0-255
#define MAX_CHISPAS 96
#define COLA        5      // largo de la estela de cada chispa, en LEDs
#define HUE_ORO     40     // las dos hojas tocadas a la vez

// ---------- Tacto y conductividad (igual que taller_garden) ----------
#define TOUCH_MEASURE   0xFFFF    // ciclos de medición (el core usa 0x1000)
#define TOUCH_SLEEP     0x1000
#define TOUCH_MUESTRAS  4         // lecturas sumadas por valor (~33 ms por hoja)
#define CAIDA_DEF       30        // tocada = señal < basal × (1 − 30 %)
#define CAIDA_MIN       10
#define CAIDA_MAX       70
#define SUELTA_MARGEN   0.10f
#define TOUCH_ON_N      3         // el taller usaba 5; acá 3 para que la luz responda al tiro
#define TOUCH_OFF_N     5
#define TOUCH_STUCK_MS  8000
#define CALIB_MS        2500
#define HOJA_MIN        20        // menos que esto: cable a GND o pin malo
#define COND_SPAN       0.06f     // 6 % de desviación del promedio = escala completa
#define COND_RATE       0.05f
#define COND_GUARDA_MS  3000UL    // tras un toque no se mide conductividad: eso es una mano
#define MEMORIA_MIN     20        // minutos del promedio lento

// ---------- ESP-NOW ----------
#define CANAL_ESPNOW  1
#define AIRE_MS       5000UL      // cada cuánto la placa con DHT comparte el aire
#define AIRE_VENCE    60000UL     // sin datos del aire por 1 min: valores por defecto
#define MANTIENE_MS   250UL       // mientras tocan, cada cuánto se avisa a las otras
#define ECO_LARGO     150         // cuántos LEDs baja el eco desde la punta

// ---------- Por dónde le llega a cada planta el toque de las otras ----------
//  Montaje en LUSH (2 dic 2026), con la entrada (DIN) de cada tira en su planta:
//    tira 1 (5 m) sube de la planta 1 y su punta se junta con la punta de la tira 3
//    tira 3 (2 m) sale de la planta 3 hacia esa misma unión
//    tira 2 (5 m) sube de la planta 2 y su punta termina en la planta 3
//  Así la luz recorre un camino: planta 2 → planta 3 → unión ← planta 1.
//  PUNTA = el eco baja desde la punta de la tira · BASE = sube desde la planta
//  como una ráfaga · el retardo es lo que tarda la corriente en «llegar».
enum : uint8_t { E_NADA = 0, E_PUNTA = 1, E_BASE = 2 };
struct Entrada { uint8_t por; uint16_t ms; };
//                       origen:   esquina 1        esquina 2        esquina 3        esquina 4
const Entrada ENTRA[N_ESQ][N_ESQ] = {
  /* llega a 1 */ { {E_NADA, 0},     {E_PUNTA, 3200},   {E_PUNTA, 1000},   {E_PUNTA, 700} },
  /* llega a 2 */ { {E_PUNTA, 3200}, {E_NADA, 0},       {E_PUNTA, 300},    {E_PUNTA, 700} },
  /* llega a 3 */ { {E_PUNTA, 2200}, {E_BASE, 2200},    {E_NADA, 0},       {E_PUNTA, 700} },
  /* llega a 4 */ { {E_PUNTA, 700},  {E_PUNTA, 700},    {E_PUNTA, 700},    {E_NADA, 0} },
};

enum : uint8_t { MSG_TOQUE = 1, MSG_MANTIENE = 2, MSG_AIRE = 3 };
struct __attribute__((packed)) Msg {
  uint8_t m1, m2, tipo, esquina, hoja;
  float nivel, temp, hum;
};
const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// =====================================================================
Preferences prefs;
#if CON_DHT
DHT dht(PIN_DHT, DHT_TYPE);
#endif
CRGB leds[N_LEDS_MAX];
int nLeds = 0;
uint8_t hueEsq = 0;
bool espNowOk = false;

struct Hoja {
  uint8_t pin;
  float raw = 0, base = -1;
  bool touched = false;
  uint8_t onCnt = 0, offCnt = 0;
  unsigned long since = 0, lastTouchMs = 0;
  double calSum = 0;
  uint32_t calN = 0;
  float memCond = NAN, condRel = 0;
  volatile uint8_t eventos = 0;      // toques nuevos para la luz (los pone la tarea de sensores)
};
Hoja hojas[N_HOJAS];
int caidaPct = CAIDA_DEF;
float touchRatio = 1.0f - CAIDA_DEF / 100.0f;
volatile unsigned long calibUntil = 0;
uint32_t touchesN = 0;

// aire: propio (CON_DHT 1) o recibido de la placa que tiene el sensor
float tempC = NAN, humRH = NAN;
unsigned long aireMs = 0;
uint32_t dhtFails = 0;

// ecos de las otras esquinas (los llena el callback de ESP-NOW)
volatile uint8_t ecoToques[N_ESQ + 1] = {0};
volatile uint8_t ecoMantiene[N_ESQ + 1] = {0};
volatile unsigned long ecoDesde[N_ESQ + 1] = {0};

// luz
struct Chispa {
  float pos, vel, brillo, fase, vfase, fin;
  uint8_t hue, sat;
  bool viva;
};
Chispa chispas[MAX_CHISPAS];
float fasePulso = 0, limBright = 255;
float acumToque[N_HOJAS] = {0, 0}, acumRocio = 0;

// =====================================================================
// Utilidades
// =====================================================================
float approach(float cur, float target, float k) { if (k > 1) k = 1; return cur + (target - cur) * k; }

float leafLevel(const Hoja &h) {
  if (h.base <= 0 || calibUntil) return 0;
  return constrain((h.base - h.raw) / (h.base * 0.5f), 0.0f, 1.0f);
}

bool hayAire() { return !isnan(tempC) && millis() - aireMs < AIRE_VENCE; }

uint8_t hueHoja(int i) { return i == 0 ? hueEsq : (uint8_t)(hueEsq + 20); }

void startCalibration() {
  for (int i = 0; i < N_HOJAS; i++) { hojas[i].calSum = 0; hojas[i].calN = 0; }
  unsigned long u = millis() + CALIB_MS;
  calibUntil = u ? u : 1;
  Serial.println("[tacto] calibrando: NO toques las hojas 2,5 s...");
}

void fijarCaida(int pct) {
  caidaPct = constrain(pct, CAIDA_MIN, CAIDA_MAX);
  touchRatio = 1.0f - caidaPct / 100.0f;
  prefs.begin("raices", false); prefs.putInt("caida", caidaPct); prefs.end();
  for (int i = 0; i < N_HOJAS; i++) { hojas[i].touched = false; hojas[i].onCnt = 0; hojas[i].offCnt = 0; }
  Serial.printf("[tacto] tocada cuando la señal baja %d %% de su basal\n", caidaPct);
}

// =====================================================================
// Sensores (corren en el núcleo 0 para no frenar la animación)
// =====================================================================
void leerHoja(Hoja &h, int n) {
  uint32_t r = 0;
  for (int i = 0; i < TOUCH_MUESTRAS; i++) r += touchRead(h.pin);
  h.raw = h.raw == 0 ? r : h.raw * 0.6f + r * 0.4f;

  if (calibUntil) { h.calSum += h.raw; h.calN++; h.touched = false; h.onCnt = 0; return; }
  if (h.base < HOJA_MIN) return;

  bool below = h.raw < h.base * touchRatio;
  bool above = h.raw > h.base * min(0.97f, touchRatio + SUELTA_MARGEN);
  if (below) { h.offCnt = 0; if (h.onCnt < 255) h.onCnt++; } else h.onCnt = 0;
  if (above) { if (h.offCnt < 255) h.offCnt++; } else h.offCnt = 0;

  if (!h.touched && h.onCnt >= TOUCH_ON_N) {
    h.touched = true; h.since = millis(); h.lastTouchMs = millis();
    touchesN++;
    if (h.eventos < 255) h.eventos = h.eventos + 1;
    Serial.printf("[hoja %d] TOCADA  señal %.0f / base %.0f\n", n, h.raw, h.base);
  }
  if (h.touched) h.lastTouchMs = millis();
  if (h.touched && h.offCnt >= TOUCH_OFF_N) { h.touched = false; Serial.printf("[hoja %d] suelta\n", n); }
  if (h.touched && millis() - h.since > TOUCH_STUCK_MS) {
    Serial.printf("[hoja %d] %d s \"tocando\": corrijo la base %.0f -> %.0f\n", n, TOUCH_STUCK_MS / 1000, h.base, h.raw);
    h.base = h.raw; h.touched = false; h.onCnt = 0;
  }
  if (!h.touched && above) {
    float k = h.raw > h.base * 1.1f ? 0.05f : 0.005f;
    h.base = h.base * (1 - k) + h.raw * k;
  }
}

void cerrarCalibracion() {
  if (!calibUntil || (long)(millis() - calibUntil) < 0) return;
  calibUntil = 0;
  for (int i = 0; i < N_HOJAS; i++) {
    Hoja &h = hojas[i];
    h.base = h.calN ? h.calSum / h.calN : -1;
    if (h.base < HOJA_MIN) Serial.printf("[hoja %d] marca %.0f: revisa el cable del GPIO %d ('t' prueba los pines)\n", i + 1, h.base, h.pin);
    else Serial.printf("[hoja %d] lista: base %.0f  umbral %.0f\n", i + 1, h.base, h.base * touchRatio);
  }
}

void actualizarConductividad(Hoja &h, float dt) {
  float k = dt / (MEMORIA_MIN * 60.0f);
  if (k > 1) k = 1;
  bool manoEncima = h.touched || (millis() - h.lastTouchMs < COND_GUARDA_MS);
  if (h.raw > 0 && !calibUntil && !manoEncima && h.base >= HOJA_MIN) {
    if (isnan(h.memCond)) h.memCond = h.raw; else h.memCond += (h.raw - h.memCond) * k;
    float rel = constrain((h.memCond - h.raw) / (h.memCond * COND_SPAN), -1.0f, 1.0f);
    h.condRel = approach(h.condRel, rel, dt * COND_RATE);
  }
}

#if CON_DHT
void leerDht() {
  float t = dht.readTemperature(), h = dht.readHumidity();
  bool ok = !isnan(t) && !isnan(h) && t > -30 && t < 70 && h >= 0 && h <= 100;
  if (ok) { tempC = t; humRH = h; aireMs = millis(); }
  else {
    dhtFails++;
    if (dhtFails % 10 == 1) Serial.println("[dht] sin lectura (¿OUT en GPIO 25? ¿+ en 3V3?)");
  }
}
#endif

void tareaSensores(void *) {
  unsigned long tCond = millis(), tDht = 0;
  for (;;) {
    for (int i = 0; i < N_HOJAS; i++) leerHoja(hojas[i], i + 1);
    cerrarCalibracion();
    unsigned long now = millis();
    if (now - tCond >= 1000) {
      float dt = (now - tCond) / 1000.0f;
      tCond = now;
      for (int i = 0; i < N_HOJAS; i++) actualizarConductividad(hojas[i], dt);
    }
#if CON_DHT
    if (now - tDht >= 3000) { tDht = now; leerDht(); }
#else
    (void)tDht;
#endif
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// =====================================================================
// ESP-NOW: las esquinas se avisan toques y comparten el aire
// =====================================================================
void procesarMsg(const uint8_t *data, int len) {
  if (len != (int)sizeof(Msg)) return;
  Msg m;
  memcpy(&m, data, sizeof(m));
  if (m.m1 != 'B' || m.m2 != 'M' || m.esquina < 1 || m.esquina > N_ESQ || m.esquina == ESQUINA) return;
  uint8_t e = m.esquina;
  if (m.tipo == MSG_TOQUE) {
    if (ecoToques[e] < 20) ecoToques[e] = ecoToques[e] + 1;
    ecoDesde[e] = millis();
  } else if (m.tipo == MSG_MANTIENE) {
    if (ecoMantiene[e] < 20) ecoMantiene[e] = ecoMantiene[e] + 1;
  } else if (m.tipo == MSG_AIRE) {
#if !CON_DHT
    if (!isnan(m.temp) && !isnan(m.hum)) { tempC = m.temp; humRH = m.hum; aireMs = millis(); }
#endif
  }
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void alRecibir(const esp_now_recv_info_t *info, const uint8_t *data, int len) { procesarMsg(data, len); }
#else
void alRecibir(const uint8_t *mac, const uint8_t *data, int len) { procesarMsg(data, len); }
#endif

void enviar(uint8_t tipo, uint8_t hoja, float nivel) {
  if (!espNowOk) return;
  Msg m;
  m.m1 = 'B'; m.m2 = 'M'; m.tipo = tipo; m.esquina = ESQUINA; m.hoja = hoja;
  m.nivel = nivel; m.temp = tempC; m.hum = humRH;
  esp_now_send(BROADCAST, (const uint8_t *)&m, sizeof(m));
}

void iniciarEspNow() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);           // sin ahorro de energía: no se pierden avisos
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(CANAL_ESPNOW, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  if (esp_now_init() != ESP_OK) { Serial.println("[esp-now] no inició: funciono sola, sin ecos"); return; }
  esp_now_register_recv_cb(alRecibir);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = CANAL_ESPNOW;
  peer.encrypt = false;
  espNowOk = esp_now_add_peer(&peer) == ESP_OK;
  Serial.printf("[esp-now] %s · mi MAC %s\n", espNowOk ? "listo" : "sin peer", WiFi.macAddress().c_str());
}

// =====================================================================
// Luz
// =====================================================================
void lanzar(float pos, float vel, float brillo, uint8_t hue, uint8_t sat, float fin) {
  for (int i = 0; i < MAX_CHISPAS; i++) {
    Chispa &c = chispas[i];
    if (c.viva) continue;
    c.pos = pos; c.vel = vel; c.brillo = brillo; c.fin = fin;
    c.fase = random8() / 40.0f; c.vfase = 8.0f + random8(20);
    c.hue = hue; c.sat = sat; c.viva = true;
    return;
  }
}

// corriente que sube de la planta al techo
void rafaga(uint8_t hue, int n, float brillo) {
  for (int i = 0; i < n; i++)
    lanzar(-(float)random(0, 25), (float)random(70, 170), brillo * (0.6f + random8() / 640.0f),
           (uint8_t)(hue + random8(12) - 6), (uint8_t)random(140, 230), nLeds + COLA);
}

// eco de otra planta: baja desde la punta del techo
void ecoBase(uint8_t hue, int n, float brillo) {
  for (int i = 0; i < n; i++)
    lanzar(-(float)random(0, 15), (float)random(50, 110), brillo * (0.6f + random8() / 640.0f),
           (uint8_t)(hue + random8(10) - 5), 200, nLeds + COLA);
}

void eco(uint8_t hue, int n, float brillo) {
  for (int i = 0; i < n; i++)
    lanzar((float)(nLeds - 1 + random(0, 15)), -(float)random(40, 90), brillo * (0.6f + random8() / 640.0f),
           (uint8_t)(hue + random8(10) - 5), 200, (float)(nLeds - 1 - ECO_LARGO));
}

void render(float dt) {
  bool aire = hayAire();
  float tc = aire ? tempC : 22.0f, rh = aire ? humRH : 50.0f;
  float cond = (hojas[0].condRel + hojas[1].condRel) * 0.5f;

  // 1. base: color por temperatura (15 °C turquesa → 30 °C ámbar), corrido por la conductividad
  float hb = constrain(130.0f - (tc - 15.0f) * (110.0f / 15.0f), 20.0f, 130.0f) + cond * 18.0f;
  // respiración que sube por la manguera: más húmedo = más lenta
  float periodo = 4.0f + rh / 100.0f * 5.0f;
  fasePulso += dt * TWO_PI / periodo;
  if (fasePulso > TWO_PI) fasePulso -= TWO_PI;
  float piso = 16.0f + fabs(cond) * 20.0f;
  for (int i = 0; i < nLeds; i++) {
    float onda = 0.5f + 0.5f * sin(fasePulso - i * 0.035f);
    leds[i] = CHSV((uint8_t)(hb + i / 12), 220, (uint8_t)(piso + onda * 40.0f));
  }

  // 2. rocío: chispas sueltas y lentas, más con más humedad
  acumRocio += dt * (0.2f + rh / 100.0f * 1.2f);
  while (acumRocio >= 1) {
    acumRocio -= 1;
    lanzar((float)random(0, nLeds / 3), (float)random(15, 35), 0.3f, (uint8_t)(hb + 30), 120, nLeds + COLA);
  }

  // 3. toque sostenido: sigue saliendo corriente mientras hay mano
  bool ambas = hojas[0].touched && hojas[1].touched;
  for (int h = 0; h < N_HOJAS; h++) {
    if (!hojas[h].touched) { acumToque[h] = 0; continue; }
    acumToque[h] += dt * (8.0f + 30.0f * leafLevel(hojas[h])) * (ambas ? 1.5f : 1.0f);
    while (acumToque[h] >= 1) {
      acumToque[h] -= 1;
      uint8_t hue = ambas && random8() < 128 ? HUE_ORO : hueHoja(h);
      lanzar(-(float)random(0, 6), (float)random(80, 180), 0.9f, (uint8_t)(hue + random8(10) - 5), (uint8_t)random(120, 230), nLeds + COLA);
    }
  }

  // 4. chispas
  for (int p = 0; p < MAX_CHISPAS; p++) {
    Chispa &c = chispas[p];
    if (!c.viva) continue;
    c.pos += c.vel * dt;
    if (c.vel > 0) c.vel *= 1.0f + 0.25f * dt;          // las que suben aceleran un poco
    c.fase += c.vfase * dt;
    if ((c.vel > 0 && c.pos > c.fin) || (c.vel < 0 && c.pos < c.fin)) { c.viva = false; continue; }
    float tw = 0.55f + 0.45f * sin(c.fase);             // titileo
    float llega = c.vel > 0 ? constrain((nLeds - c.pos) / 40.0f, 0.0f, 1.0f)
                            : constrain((c.pos - c.fin) / 40.0f, 0.0f, 1.0f);
    float b = c.brillo * tw * llega;
    int dir = c.vel > 0 ? 1 : -1;
    for (int k = 0; k < COLA; k++) {
      int idx = (int)c.pos - dir * k;
      if (idx < 0 || idx >= nLeds) continue;
      float f = 1.0f - k / (float)COLA;
      f *= f;
      uint8_t v = (uint8_t)constrain(b * f * 255.0f, 0.0f, 255.0f);
      uint8_t s = k == 0 ? c.sat / 3 : c.sat;           // la cabeza casi blanca: el brillo
      leds[idx] += CHSV(c.hue, s, v);
    }
    if (random8() < 25) {                               // destellos sueltos detrás de la chispa
      int idx = (int)c.pos - dir * (int)random(COLA, COLA + 25);
      if (idx >= 0 && idx < nLeds) leds[idx] += CHSV(c.hue, 60, (uint8_t)constrain(b * 160.0f, 0.0f, 255.0f));
    }
  }

  // 5. limitador de corriente (el de monstera2)
  uint32_t mw = calculate_unscaled_power_mW(leds, nLeds);
  float allowed = mw > 0 ? min(255.0f, 255.0f * (5.0f * MAX_MA) / mw) : 255.0f;
  limBright = approach(limBright, allowed, dt * (allowed < limBright ? 8.0f : 0.8f));
  FastLED.setBrightness((uint8_t)min((float)LED_BRIGHT, limBright));
}

// =====================================================================
// Consola
// =====================================================================
void printStatus() {
  char aire[40];
  if (hayAire()) snprintf(aire, sizeof(aire), "%.1f C %.0f %% (%s)", tempC, humRH, CON_DHT ? "propio" : "recibido");
  else snprintf(aire, sizeof(aire), "sin dato (uso 22 C 50 %%)");
  Serial.printf("[esquina %d] hojas %.0f / %.0f · base %.0f / %.0f · %s %s · cond %+.2f / %+.2f · aire %s · esp-now %s · toques %lu\n",
                ESQUINA, hojas[0].raw, hojas[1].raw, hojas[0].base, hojas[1].base,
                hojas[0].touched ? "TOCADA" : "--", hojas[1].touched ? "TOCADA" : "--",
                hojas[0].condRel, hojas[1].condRel, aire, espNowOk ? "OK" : "--", (unsigned long)touchesN);
}

void probarTouch() {
  const uint8_t pines[] = {4, 0, 2, 15, 13, 12, 14, 27, 33, 32};
  Serial.print("[touch] ");
  for (uint8_t p : pines) Serial.printf("D%d=%d  ", p, (int)touchRead(p));
  Serial.println();
}

void readConsole() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'b') startCalibration();
    else if (c == 'i') printStatus();
    else if (c == 't') probarTouch();
    else if (c == '+' || c == '-') fijarCaida(caidaPct + (c == '+' ? -5 : 5));   // + más sensible
  }
}

// =====================================================================
void setup() {
  Serial.begin(115200);
  delay(200);
  nLeds = LED_PER_M * METROS[ESQUINA - 1];
  if (nLeds > N_LEDS_MAX) nLeds = N_LEDS_MAX;
  hueEsq = HUE_ESQ[ESQUINA - 1];
  for (int i = 0; i < N_HOJAS; i++) hojas[i].pin = HOJA_PINS[i];

  prefs.begin("raices", true);
  caidaPct = constrain(prefs.getInt("caida", CAIDA_DEF), CAIDA_MIN, CAIDA_MAX);
  prefs.end();
  touchRatio = 1.0f - caidaPct / 100.0f;

  Serial.println();
  Serial.println("==============================================");
  Serial.printf(" Biomechanics x LUSH - RAICES  %s\n", FW_VERSION);
  Serial.printf(" Esquina %d · %d LEDs en GPIO %d · hojas GPIO %d y %d · DHT %s\n",
                ESQUINA, nLeds, PIN_LED, HOJA_PINS[0], HOJA_PINS[1], CON_DHT ? "SI (GPIO 25)" : "no");
  Serial.printf(" Tira: %s · limite %d mA\n", TIRA_POR_USB ? "desde el USB-C/VIN" : "fuente 5 V 10 A", MAX_MA);
  Serial.println(" Consola: b recalibrar · + / - sensibilidad · i info · t pines touch");
  Serial.println("==============================================");

#if CON_DHT
  dht.begin();
#endif
  touchSetCycles(TOUCH_MEASURE, TOUCH_SLEEP);

  FastLED.addLeds<WS2812B, PIN_LED, GRB>(leds, nLeds);
  FastLED.setDither(0);
  FastLED.setBrightness(0);
  FastLED.clear(true);

  iniciarEspNow();
  startCalibration();
  xTaskCreatePinnedToCore(tareaSensores, "sensores", 6144, nullptr, 1, nullptr, 0);
}

void loop() {
  static unsigned long tFrame = 0, tAire = 0, tPrint = 0, tMant = 0;
  unsigned long now = millis();
  readConsole();

  // toques propios → ráfaga hacia el techo + aviso a las otras esquinas
  for (int i = 0; i < N_HOJAS; i++) {
    while (hojas[i].eventos) {
      hojas[i].eventos = hojas[i].eventos - 1;
      rafaga(hueHoja(i), 16, 1.0f);
      enviar(MSG_TOQUE, i + 1, 1.0f);
    }
  }
  if (now - tMant >= MANTIENE_MS) {
    tMant = now;
    for (int i = 0; i < N_HOJAS; i++) if (hojas[i].touched) enviar(MSG_MANTIENE, i + 1, leafLevel(hojas[i]));
  }

  // ecos de las otras plantas, bajando desde el techo
  for (int e = 1; e <= N_ESQ; e++) {
    const Entrada &en = ENTRA[ESQUINA - 1][e - 1];
    if (en.por == E_NADA) { ecoToques[e] = 0; ecoMantiene[e] = 0; continue; }
    if (ecoToques[e] && now - ecoDesde[e] >= en.ms) {
      int n = ecoToques[e];
      ecoToques[e] = 0;
      if (en.por == E_BASE) ecoBase(HUE_ESQ[e - 1], min(6 + n * 3, 14), 0.6f);
      else eco(HUE_ESQ[e - 1], min(6 + n * 3, 14), 0.6f);
    }
    if (ecoMantiene[e]) {
      ecoMantiene[e] = ecoMantiene[e] - 1;
      if (en.por == E_BASE) ecoBase(HUE_ESQ[e - 1], 1, 0.45f);
      else eco(HUE_ESQ[e - 1], 1, 0.45f);
    }
  }

#if CON_DHT
  if (now - tAire >= AIRE_MS) { tAire = now; if (hayAire()) enviar(MSG_AIRE, 0, 0); }
#else
  (void)tAire;
#endif
  if (now - tPrint >= 10000) { tPrint = now; printStatus(); }

  if (now - tFrame >= 16) {
    float dt = (now - tFrame) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    tFrame = now;
    render(dt);
    FastLED.show();
  }
}
