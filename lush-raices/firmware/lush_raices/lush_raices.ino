// =====================================================================
//  Biomechanics × LUSH · RAÍCES DE LUZ 2.0  (una placa por planta)
//
//  Las tres tiras son UN solo camino de luz (720 LED):
//
//    planta 2 ──tira 2 (5 m)──▶ planta 3 ──tira corta (2 m)──▶ unión ◀──tira 1 (5 m)── planta 1
//    g = 0                       g = 300                         g = 420              g = 719
//
//  «g» es la posición en ese camino. Cada placa dibuja solo su tramo, pero
//  simula el camino entero: así un destello pasa de una tira a otra sin salto.
//
//  QUÉ HACE
//    Toque      planta 1 o 2 → el destello viaja hacia la planta 3.
//               planta 3 → sale en paralelo hacia la 1 y hacia la 2.
//               Al llegar deja un halo en la planta de destino (~6 s).
//    Color      la escena (folk, soul, funk, disco) pone 3 colores repartidos
//               por el camino. La tonalidad del track y el tinte la giran.
//               Nunca cambia toda la línea de golpe: el cambio nace en una
//               planta y avanza como una ola («ola de color»).
//    Sensores   temperatura → corre la paleta a cálido/frío · conductividad
//               de cada planta → matiz propio cerca de ella.
//    Música     latido que sale de las plantas en cada golpe, respiración al
//               ritmo del track, chispas según la energía.
//    Sin booth  si el puente no habla por 10 s, sigue sola en escena folk.
//
//  ESP-NOW (radio directa entre ESP32, sin router): ver LEEME_ESPNOW.md
//
//  CONEXIONES (ESP32 DevKit 30 pines, USB-C, CH340)
//    Tira WS2812B   DIN (verde) -> D16 · GND de la tira también a un GND del ESP32
//    Hoja 1 -> D4 · Hoja 2 -> D27 · DHT (solo CON_DHT 1): + 3V3 · OUT D25 · − GND
//
//  Librerías: FastLED · DHT sensor library + Adafruit Unified Sensor (si
//  CON_DHT 1). Placa «ESP32 Dev Module», core esp32 2.0.17. Monitor a 115200.
//  Consola: b recalibrar · + / - sensibilidad · i info · e estado del booth · t pines touch
// =====================================================================

// ============== LO ÚNICO QUE CAMBIA ENTRE PLACAS ==============
#define ESQUINA       1  // 1, 2 o 3
#define CON_DHT       1  // 1 solo en la planta 1 (la que tiene el sensor de aire)
#define TIRA_POR_USB  1  // 0 = tira con fuente 5 V 10 A · 1 = tira desde el VIN/USB-C del ESP32
#define REPETIDOR     0  // 1 = esta planta repite los mensajes (si el booth no llega a todas)
// ===============================================================

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_arduino_version.h>
#include <Preferences.h>
#include <FastLED.h>
#if CON_DHT
#include <DHT.h>
#define DHT_TYPE  DHT22   // DHT21 si es el AM2301 de cable
#endif

#define FW_VERSION "raices 2.0"

#if ESQUINA < 1 || ESQUINA > 3
#error "ESQUINA tiene que ser 1, 2 o 3"
#endif

// ---------- Pines ----------
#define PIN_LED   16
#define PIN_DHT   25
#define N_HOJAS   2
const uint8_t HOJA_PINS[N_HOJAS] = {4, 27};

// ---------- El camino ----------
#define LED_PER_M   60
const uint8_t METROS[4] = {0, 5, 5, 2};   // [esquina]: la 3 lleva la tira corta
// Se calculan en setup(): tramo de cada esquina en el camino y dónde está cada planta.
struct Tramo { int g0; int n; bool inv; };  // inv: el LED 0 está en la punta alta del tramo
Tramo TRAMO[4];
int G_PLANTA[4];
int NG = 0;               // largo total del camino
int nLeds = 0;            // LEDs de esta placa
#define N_LEDS_MAX  (LED_PER_M * 5)

// ---------- LEDs ----------
#if TIRA_POR_USB
#define MAX_MA      400
#else
#define MAX_MA      5000
#endif
#define LED_BRIGHT  220
#define COLA        6
#define HALO_LARGO  45      // LEDs que ilumina el halo a cada lado de la planta
#define HALO_SEG    6.0f    // segundos que dura el halo

// ---------- Escenas: 3 colores (grados 0-360) y saturación ----------
#define N_ESC 4
const int16_t PAL[N_ESC][3] = {
  {28, 95, 345},     // 0 folk: tierra, musgo, rosa seco
  {15, 320, 45},     // 1 soul: ámbar, magenta, oro
  {290, 40, 170},    // 2 funk: violeta, naranja, turquesa
  {320, 190, 55},    // 3 disco: fucsia, cian, oro
};
const uint8_t SAT_ESC[N_ESC] = {170, 200, 220, 240};

// ---------- Interruptores del panel (bits de «sw») ----------
enum { SW_TACTO = 0, SW_COND, SW_TEMP, SW_TONO, SW_BEAT, SW_ENER, SW_RESP, SW_ROCIO, SW_HALO };
#define SW_TODO_SOLA  0x1EF       // todo menos el latido (sin booth no hay música)

// ---------- Tacto y conductividad (igual que raices 1.x) ----------
#define TOUCH_MEASURE   0xFFFF
#define TOUCH_SLEEP     0x1000
#define TOUCH_MUESTRAS  4
#define CAIDA_DEF       30
#define CAIDA_MIN       10
#define CAIDA_MAX       70
#define SUELTA_MARGEN   0.10f
#define TOUCH_ON_N      3
#define TOUCH_OFF_N     5
#define TOUCH_STUCK_MS  8000
#define CALIB_MS        2500
#define HOJA_MIN        20
#define COND_SPAN       0.06f
#define COND_RATE       0.05f
#define COND_GUARDA_MS  3000UL
#define MEMORIA_MIN     20

// ---------- ESP-NOW ----------
#define CANAL_ESPNOW  1
#define MANTIENE_MS   250UL
#define PLANTA_MS     1000UL     // cada cuánto cada planta cuenta su estado
#define BOOTH_VENCE   10000UL    // sin noticias del puente: sigue sola
#define AIRE_VENCE    60000UL

enum : uint8_t { MSG_RAFAGA = 1, MSG_PLANTA = 2, MSG_ESTADO = 3, MSG_LATIDO = 4 };
// Un solo formato para todos los mensajes (el mismo en el puente).
struct __attribute__((packed)) Msg {
  uint8_t m1, m2, tipo, emisor, ttl;     // 'R','2' · tipo · quién lo manda (0 = puente) · saltos
  uint16_t seq;                          // número de mensaje (para no repetir)
  // RAFAGA: un toque que sale de una planta
  uint8_t origen, hoja, hue, n;          // hue 255 = que cada placa use el color de la planta
  uint16_t seed;                         // semilla: todas las placas dibujan las mismas chispas
  uint8_t brillo;
  // PLANTA: estado de cada planta (cada 1 s)
  int8_t cond1, cond2;                   // conductividad −100..100
  uint8_t tocadas;
  uint16_t toques;
  int16_t temp10;                        // décimas de °C (−999 = sin dato)
  uint8_t hum;
  // ESTADO: lo que manda el booth
  uint8_t esc;
  int16_t offDeg;                        // giro de la paleta (tonalidad + tinte), grados
  uint8_t mezcla;                        // 0 sensores · 255 música
  uint16_t olaSeq;                       // cambia = nueva ola de color
  uint8_t olaOrigen;                     // planta donde nace la ola
  uint16_t olaMs;                        // lo que tarda en recorrer el camino
  uint8_t brilloG, energia, suave;
  uint16_t sw;
  uint16_t bpm10;
  // LATIDO
  uint8_t fuerza;
};
const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// =====================================================================
Preferences prefs;
#if CON_DHT
DHT dht(PIN_DHT, DHT_TYPE);
#endif
CRGB leds[N_LEDS_MAX];
float hcur[N_LEDS_MAX];       // tono actual de cada LED (0-256), se acerca suave al objetivo
bool espNowOk = false;
uint16_t miSeq = 0;

struct Hoja {
  uint8_t pin;
  float raw = 0, base = -1;
  bool touched = false;
  uint8_t onCnt = 0, offCnt = 0;
  unsigned long since = 0, lastTouchMs = 0;
  double calSum = 0;
  uint32_t calN = 0;
  float memCond = NAN, condRel = 0;
  volatile uint8_t eventos = 0;
};
Hoja hojas[N_HOJAS];
int caidaPct = CAIDA_DEF;
float touchRatio = 1.0f - CAIDA_DEF / 100.0f;
volatile unsigned long calibUntil = 0;
uint32_t touchesN = 0;

// aire y conductividad de todas las plantas
float tempC = NAN, humRH = NAN;
unsigned long aireMs = 0;
uint32_t dhtFails = 0;
float condPlanta[4] = {0, 0, 0, 0};
float tempOff = 0;

// estado del booth
struct Estado {
  uint8_t esc = 0; int16_t offDeg = 0; uint8_t mezcla = 0;
  uint16_t olaSeq = 0; uint8_t olaOrigen = 1; uint16_t olaMs = 8000;
  uint8_t brillo = 200, energia = 60, suave = 128;
  uint16_t sw = SW_TODO_SOLA; uint16_t bpm10 = 0;
};
Estado est;                         // el último que llegó
unsigned long boothMs = 0;          // cuándo llegó
bool boothVisto = false;
struct Paleta { uint8_t esc; int16_t off; };
Paleta palVieja = {0, 0}, palNueva = {0, 0};
uint16_t olaSeqActual = 0;
unsigned long olaT0 = 0;
int olaG = 0;
float olaV = 100;                   // LED por segundo
bool olaViva = false;

// mensajes que llegan (los deja el callback, los usa loop)
#define COLA_RX 16
Msg rx[COLA_RX];
volatile uint8_t rxIn = 0, rxOut = 0;
uint16_t vistos[5][4];              // últimos seq de cada emisor (0 puente, 1-3 plantas)
uint8_t vistosI[5];

// destellos en el camino
struct Rafaga {
  bool viva; unsigned long t0; uint16_t seed; uint8_t n, hue;
  int8_t dir; int g0, gFin; uint8_t dest; float brillo; bool llego;
};
#define MAX_RAF 14
Rafaga raf[MAX_RAF];

struct Halo { float fuerza; uint8_t hue; };
Halo halo[4];

struct Latido { unsigned long t0; float fuerza; };
#define MAX_LAT 4
Latido lat[MAX_LAT];

// chispas locales (energía y rocío)
struct Chispa { float pos, vel, brillo, fase, fin; uint8_t hue, sat; bool viva; };
#define MAX_CHISPAS 48
Chispa chispas[MAX_CHISPAS];

float fasePulso = 0, limBright = 255, acumEner = 0, acumRocio = 0;

// =====================================================================
// Utilidades
// =====================================================================
float approach(float cur, float target, float k) { if (k > 1) k = 1; return cur + (target - cur) * k; }
bool sw(int bit) { return (est.sw >> bit) & 1; }
bool hayAire() { return !isnan(tempC) && millis() - aireMs < AIRE_VENCE; }
bool boothVivo() { return boothVisto && millis() - boothMs < BOOTH_VENCE; }
float wrap360(float h) { h = fmodf(h, 360.0f); return h < 0 ? h + 360.0f : h; }
float difHue256(float a, float b) { float d = fmodf(b - a + 384.0f, 256.0f); if (d < 0) d += 256.0f; return d - 128.0f; }

int gDeLocal(int i) { const Tramo &t = TRAMO[ESQUINA]; return t.inv ? t.g0 + t.n - 1 - i : t.g0 + i; }
int localDeG(int g) {
  const Tramo &t = TRAMO[ESQUINA];
  if (g < t.g0 || g >= t.g0 + t.n) return -1;
  return t.inv ? t.g0 + t.n - 1 - g : g - t.g0;
}
int distPlanta(int g) {
  int d = 100000;
  for (int k = 1; k <= 3; k++) d = min(d, abs(g - G_PLANTA[k]));
  return d;
}

// tono (0-256) de la paleta en un punto del camino
float hueEn(int g, const Paleta &p) {
  float t = (float)g / NG * 3.0f;
  int i0 = (int)t;
  float f = t - i0; f = f * f * (3 - 2 * f);
  float a = PAL[p.esc][i0 % 3], b = PAL[p.esc][(i0 + 1) % 3];
  float d = fmodf(b - a + 540.0f, 360.0f) - 180.0f;
  float h = a + d * f + p.off;
  if (sw(SW_TEMP)) h += tempOff;
  if (sw(SW_COND))
    for (int k = 1; k <= 3; k++) { float dg = g - G_PLANTA[k]; h += condPlanta[k] * 40.0f * expf(-dg * dg / 4000.0f); }
  return wrap360(h) * 256.0f / 360.0f;
}

const Paleta &paletaEn(int g) {
  if (!olaViva) return palNueva;
  float r = olaV * (millis() - olaT0) / 1000.0f;
  return abs(g - olaG) <= r ? palNueva : palVieja;
}

// color de destello de una planta: los otros dos colores de la paleta
uint8_t hueDestello(uint8_t planta, uint8_t hoja) {
  int k = (planta + hoja) % 3;
  return (uint8_t)(wrap360(PAL[palNueva.esc][k] + palNueva.off) * 256.0f / 360.0f);
}

uint32_t prng(uint32_t s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }

// =====================================================================
// Sensores (núcleo 0)
// =====================================================================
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
  else if (++dhtFails % 10 == 1) Serial.println("[dht] sin lectura (¿OUT en D25? ¿+ en 3V3?)");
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
// ESP-NOW
// =====================================================================
bool yaVisto(uint8_t emisor, uint16_t seq) {
  if (emisor > 4) return true;
  for (int i = 0; i < 4; i++) if (vistos[emisor][i] == seq) return true;
  vistos[emisor][vistosI[emisor]] = seq;
  vistosI[emisor] = (vistosI[emisor] + 1) % 4;
  return false;
}

void alRecibirDatos(const uint8_t *data, int len) {
  if (len != (int)sizeof(Msg)) return;
  uint8_t sig = (rxIn + 1) % COLA_RX;
  if (sig == rxOut) return;                      // cola llena: se pierde uno
  memcpy(&rx[rxIn], data, sizeof(Msg));
  rxIn = sig;
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void alRecibir(const esp_now_recv_info_t *info, const uint8_t *data, int len) { alRecibirDatos(data, len); }
#else
void alRecibir(const uint8_t *mac, const uint8_t *data, int len) { alRecibirDatos(data, len); }
#endif

void enviar(Msg &m) {
  if (!espNowOk) return;
  m.m1 = 'R'; m.m2 = '2'; m.emisor = ESQUINA; m.ttl = 1; m.seq = ++miSeq;
  esp_now_send(BROADCAST, (const uint8_t *)&m, sizeof(m));
}

void iniciarEspNow() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(CANAL_ESPNOW, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  if (esp_now_init() != ESP_OK) { Serial.println("[esp-now] no inició: funciono sola"); return; }
  esp_now_register_recv_cb(alRecibir);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = CANAL_ESPNOW;
  peer.encrypt = false;
  espNowOk = esp_now_add_peer(&peer) == ESP_OK;
  Serial.printf("[esp-now] %s · canal %d · mi MAC %s\n", espNowOk ? "listo" : "sin peer", CANAL_ESPNOW, WiFi.macAddress().c_str());
}

// =====================================================================
// Destellos en el camino
// =====================================================================
void nuevaRafaga(int8_t dir, int g0, int gFin, uint8_t dest, uint16_t seed, uint8_t n, uint8_t hue, float brillo) {
  int libre = -1;
  for (int i = 0; i < MAX_RAF; i++) if (!raf[i].viva) { libre = i; break; }
  if (libre < 0) return;
  Rafaga &r = raf[libre];
  r.viva = true; r.t0 = millis(); r.seed = seed; r.n = n; r.hue = hue;
  r.dir = dir; r.g0 = g0; r.gFin = gFin; r.dest = dest; r.brillo = brillo; r.llego = false;
}

// planta 1 o 2 → hacia la 3 · planta 3 → hacia la 1 y la 2 a la vez
void lanzarRuta(uint8_t origen, uint8_t hoja, uint8_t hue, uint16_t seed, uint8_t n, float brillo) {
  if (hue == 255) hue = hueDestello(origen, hoja);
  if (origen == 1) nuevaRafaga(-1, G_PLANTA[1], G_PLANTA[3], 3, seed, n, hue, brillo);
  else if (origen == 2) nuevaRafaga(+1, G_PLANTA[2], G_PLANTA[3], 3, seed, n, hue, brillo);
  else if (origen == 3) {
    nuevaRafaga(+1, G_PLANTA[3], G_PLANTA[1], 1, seed, n, hue, brillo);
    nuevaRafaga(-1, G_PLANTA[3], G_PLANTA[2], 2, seed ^ 0x5A5A, n, hue, brillo);
  }
}

bool hayToque() {
  for (int i = 0; i < MAX_RAF; i++) if (raf[i].viva && raf[i].brillo > 0.8f) return true;
  return false;
}

void dibujarRafagas() {
  unsigned long now = millis();
  for (int ri = 0; ri < MAX_RAF; ri++) {
    Rafaga &r = raf[ri];
    if (!r.viva) continue;
    float t = (now - r.t0) / 1000.0f;
    bool quedan = false;
    uint32_t s = r.seed * 2654435761u + 1;
    for (int k = 0; k < r.n; k++) {
      s = prng(s);
      float off = s % 24, v0 = 90 + (s >> 8) % 70, br = 0.6f + ((s >> 16) % 40) / 100.0f;
      int8_t hj = (int8_t)((s >> 22) % 13) - 6;
      uint8_t sat = 170 + (s >> 26) % 60;
      float d = v0 * t * (1.0f + 0.125f * t) - off;
      if (d < 0) { quedan = true; continue; }
      float g = r.g0 + r.dir * d;
      if (r.dir * (g - r.gFin) > 0) {                 // pasó su destino
        if (!r.llego) {
          r.llego = true;
          if (sw(SW_HALO)) { Halo &h = halo[r.dest]; h.fuerza = min(1.0f, h.fuerza + 0.5f * r.brillo); h.hue = r.hue; }
        }
        continue;
      }
      quedan = true;
      float tw = 0.65f + 0.35f * sinf(t * (9 + k) + k);
      float b = r.brillo * br * tw;
      for (int c = 0; c < COLA; c++) {
        int li = localDeG((int)(g - r.dir * c * 1.5f));
        if (li < 0) continue;
        float f = 1.0f - c / (float)COLA; f *= f;
        leds[li] += CHSV(r.hue + hj, c == 0 ? sat / 2 : sat, (uint8_t)constrain(b * f * 255.0f, 0.0f, 255.0f));
      }
    }
    if (!quedan || t > 12) r.viva = false;
  }
}

// =====================================================================
// Mensajes que llegan
// =====================================================================
void aplicarEstado(const Msg &m) {
  est.esc = m.esc < N_ESC ? m.esc : 0; est.offDeg = m.offDeg; est.mezcla = m.mezcla;
  uint8_t oo = m.olaOrigen; uint16_t om = m.olaMs;
  est.olaOrigen = oo < 1 ? 1 : (oo > 3 ? 3 : oo); est.olaMs = om < 1000 ? 1000 : om;
  est.brillo = m.brilloG; est.energia = m.energia; est.suave = m.suave;
  est.sw = m.sw; est.bpm10 = m.bpm10;
  bool primera = !boothVisto;
  boothVisto = true; boothMs = millis();
  if (primera) { palVieja = palNueva = {est.esc, est.offDeg}; olaSeqActual = m.olaSeq; Serial.println("[booth] conectado"); return; }
  if (m.olaSeq != olaSeqActual) {                // nueva ola de color
    olaSeqActual = m.olaSeq;
    palVieja = palNueva;
    palNueva = {est.esc, est.offDeg};
    olaT0 = millis(); olaG = G_PLANTA[est.olaOrigen]; olaV = NG / (est.olaMs / 1000.0f); olaViva = true;
    Serial.printf("[ola] escena %d giro %d desde la planta %d\n", est.esc, est.offDeg, est.olaOrigen);
  }
}

void procesarMensajes() {
  while (rxOut != rxIn) {
    Msg m = rx[rxOut];
    rxOut = (rxOut + 1) % COLA_RX;
    if (m.m1 != 'R' || m.m2 != '2' || m.emisor == ESQUINA) continue;
    if (yaVisto(m.emisor, m.seq)) continue;
#if REPETIDOR
    if (m.ttl > 0 && espNowOk) { Msg r = m; r.ttl = 0; esp_now_send(BROADCAST, (const uint8_t *)&r, sizeof(r)); }
#endif
    switch (m.tipo) {
      case MSG_RAFAGA: lanzarRuta(m.origen, m.hoja, m.hue, m.seed, m.n, m.brillo / 255.0f); break;
      case MSG_ESTADO: if (m.emisor == 0) aplicarEstado(m); break;
      case MSG_LATIDO:
        if (sw(SW_BEAT)) for (int i = 0; i < MAX_LAT; i++) if (millis() - lat[i].t0 > 1600) { lat[i].t0 = millis(); lat[i].fuerza = m.fuerza / 255.0f; break; }
        break;
      case MSG_PLANTA:
        if (m.emisor >= 1 && m.emisor <= 3) condPlanta[m.emisor] = (m.cond1 + m.cond2) / 200.0f;
#if !CON_DHT
        if (m.temp10 > -999) { tempC = m.temp10 / 10.0f; humRH = m.hum; aireMs = millis(); }
#endif
        break;
    }
  }
}

// =====================================================================
// Luz
// =====================================================================
void lanzarLocal(float pos, float vel, float brillo, uint8_t hue, uint8_t sat, float fin) {
  for (int i = 0; i < MAX_CHISPAS; i++) {
    Chispa &c = chispas[i];
    if (c.viva) continue;
    c.pos = pos; c.vel = vel; c.brillo = brillo; c.fin = fin; c.fase = random8() / 40.0f;
    c.hue = hue; c.sat = sat; c.viva = true;
    return;
  }
}

// las plantas que caen dentro de este tramo (en coordenadas locales) y hacia dónde sale la luz
int plantasLocales(int *pos, int *dir) {
  int n = 0;
  for (int k = 1; k <= 3; k++) {
    int li = localDeG(G_PLANTA[k]);
    if (li < 0) {                                  // la planta 3 está justo después de la punta de la tira 2
      if (G_PLANTA[k] == TRAMO[ESQUINA].g0 + TRAMO[ESQUINA].n) li = TRAMO[ESQUINA].inv ? 0 : nLeds - 1;
      else continue;
    }
    pos[n] = li; dir[n] = li < nLeds / 2 ? 1 : -1; n++;
  }
  return n;
}

void render(float dt) {
  unsigned long now = millis();
  bool vivo = boothVivo();
  if (!vivo) { est.sw = SW_TODO_SOLA; est.energia = 60; est.brillo = 200; est.mezcla = 0; est.bpm10 = 0; }
  if (olaViva && olaV * (now - olaT0) / 1000.0f > NG) olaViva = false;

  // temperatura: corre la paleta (como mucho un cuarto de rueda), siempre lento
  float m = est.mezcla / 255.0f;
  float tObj = hayAire() ? constrain((tempC - 22.0f) * -6.0f * (1.0f - m * 0.5f), -90.0f, 90.0f) : 0;
  tempOff = approach(tempOff, tObj, dt * 0.05f);
  condPlanta[ESQUINA] = (hojas[0].condRel + hojas[1].condRel) * 0.5f;

  bool toque = hayToque();
  float bpm = est.bpm10 / 10.0f;
  float ener = sw(SW_ENER) ? est.energia / 255.0f : 0.1f;
  bool latido = sw(SW_BEAT) && bpm > 30;
  float periodo = bpm > 30 ? 4 * 60.0f / bpm : 4.0f + (hayAire() ? humRH : 50) / 100.0f * 5.0f;
  fasePulso += dt * TWO_PI / periodo;
  if (fasePulso > TWO_PI) fasePulso -= TWO_PI;
  float kHue = dt * (0.4f + (1.0f - est.suave / 255.0f) * 1.6f);
  uint8_t sat = SAT_ESC[est.esc < N_ESC ? est.esc : 0];

  // 1. fondo: color de la paleta (con la ola), respiración y latidos que salen de las plantas
  for (int i = 0; i < nLeds; i++) {
    int g = gDeLocal(i);
    float obj = hueEn(g, paletaEn(g));
    hcur[i] += difHue256(hcur[i], obj) * min(1.0f, kHue);
    if (hcur[i] < 0) hcur[i] += 256;
    if (hcur[i] >= 256) hcur[i] -= 256;
    int dp = distPlanta(g);
    float b = 18;
    if (sw(SW_RESP) && !latido) b += 40.0f * (0.5f + 0.5f * sinf(fasePulso - dp * 0.035f));
    else if (sw(SW_RESP)) b += 16;
    for (int k = 0; k < MAX_LAT; k++) {
      float tl = (now - lat[k].t0) / 1000.0f;
      if (tl > 1.6f) continue;
      float r = tl * 240.0f, w = expf(-(dp - r) * (dp - r) / 900.0f);
      b += w * lat[k].fuerza * 90.0f * (toque ? 0.5f : 1.0f) * (1.0f - tl / 1.6f);
    }
    leds[i] = CHSV((uint8_t)hcur[i], sat, (uint8_t)constrain(b, 0.0f, 255.0f));
  }

  // 2. halos en las plantas (también en la punta de otra tira si la planta está ahí)
  for (int k = 1; k <= 3; k++) {
    Halo &h = halo[k];
    if (h.fuerza <= 0) continue;
    h.fuerza -= dt / HALO_SEG;
    if (h.fuerza < 0) { h.fuerza = 0; continue; }
    for (int d = 0; d < HALO_LARGO; d++) {
      float f = 1.0f - d / (float)HALO_LARGO; f *= f;
      uint8_t v = (uint8_t)constrain(h.fuerza * f * 200.0f * (0.85f + 0.15f * sinf(now / 300.0f)), 0.0f, 255.0f);
      int a = localDeG(G_PLANTA[k] + d), b2 = localDeG(G_PLANTA[k] - d);
      if (a >= 0) leds[a] += CHSV(h.hue, 210, v);
      if (b2 >= 0 && d > 0) leds[b2] += CHSV(h.hue, 210, v);
    }
  }

  // 3. chispas de la música (energía) y rocío, locales
  int pp[3], pd[3];
  int np = plantasLocales(pp, pd);
  acumEner += dt * ener * 6.0f * (toque ? 0.5f : 1.0f);
  while (acumEner >= 1 && np > 0) {
    acumEner -= 1;
    int k = random(0, np);
    float lejos = random(60, 140);
    lanzarLocal(pp[k], pd[k] * (float)random(70, 150), 0.5f, (uint8_t)(hcur[pp[k]] + 40), 200, pp[k] + pd[k] * lejos);
  }
  if (sw(SW_ROCIO)) {
    acumRocio += dt * (0.2f + (hayAire() ? humRH : 50) / 100.0f * 1.0f);
    while (acumRocio >= 1) {
      acumRocio -= 1;
      int p = random(0, nLeds);
      lanzarLocal(p, random(2) ? 20 : -20, 0.3f, (uint8_t)(hcur[p] + 30), 110, p + (random(2) ? 30 : -30));
    }
  }
  for (int p = 0; p < MAX_CHISPAS; p++) {
    Chispa &c = chispas[p];
    if (!c.viva) continue;
    c.pos += c.vel * dt; c.fase += 10 * dt;
    if ((c.vel > 0 && c.pos > c.fin) || (c.vel < 0 && c.pos < c.fin) || c.pos < -COLA || c.pos > nLeds + COLA) { c.viva = false; continue; }
    float b = c.brillo * (0.55f + 0.45f * sinf(c.fase)) * constrain(fabsf(c.fin - c.pos) / 30.0f, 0.0f, 1.0f);
    int dir = c.vel > 0 ? 1 : -1;
    for (int k = 0; k < 4; k++) {
      int idx = (int)c.pos - dir * k;
      if (idx < 0 || idx >= nLeds) continue;
      float f = 1.0f - k / 4.0f;
      leds[idx] += CHSV(c.hue, c.sat, (uint8_t)constrain(b * f * f * 255.0f, 0.0f, 255.0f));
    }
  }

  // 4. destellos del camino
  dibujarRafagas();

  // 5. brillo general y limitador de corriente
  uint32_t mw = calculate_unscaled_power_mW(leds, nLeds);
  float allowed = mw > 0 ? min(255.0f, 255.0f * (5.0f * MAX_MA) / mw) : 255.0f;
  limBright = approach(limBright, allowed, dt * (allowed < limBright ? 8.0f : 0.8f));
  float maxB = LED_BRIGHT * est.brillo / 255.0f;
  FastLED.setBrightness((uint8_t)min(maxB, limBright));
}

// =====================================================================
// Consola
// =====================================================================
void printStatus() {
  char aire[40];
  if (hayAire()) snprintf(aire, sizeof(aire), "%.1f C %.0f %%", tempC, humRH);
  else snprintf(aire, sizeof(aire), "sin dato");
  Serial.printf("[planta %d] hojas %.0f / %.0f · base %.0f / %.0f · %s %s · cond %+.2f / %+.2f · aire %s · booth %s · toques %lu\n",
                ESQUINA, hojas[0].raw, hojas[1].raw, hojas[0].base, hojas[1].base,
                hojas[0].touched ? "TOCADA" : "--", hojas[1].touched ? "TOCADA" : "--",
                hojas[0].condRel, hojas[1].condRel, aire, boothVivo() ? "OK" : "sola", (unsigned long)touchesN);
}

void printBooth() {
  if (!boothVisto) { Serial.println("[booth] nunca lo he escuchado: ¿puente encendido? ¿canal 1?"); return; }
  Serial.printf("[booth] hace %lu ms · escena %d · giro %d · mezcla %d · brillo %d · energía %d · suave %d · sw 0x%03X · %.1f BPM · ola %u\n",
                millis() - boothMs, est.esc, est.offDeg, est.mezcla, est.brillo, est.energia, est.suave, est.sw, est.bpm10 / 10.0f, olaSeqActual);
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
    else if (c == 'e') printBooth();
    else if (c == 't') probarTouch();
    else if (c == '+' || c == '-') fijarCaida(caidaPct + (c == '+' ? -5 : 5));
  }
}

// =====================================================================
void setup() {
  Serial.begin(115200);
  delay(200);
  // el camino: tira 2 · tira 3 · tira 1 (al revés)
  int n1 = LED_PER_M * METROS[1], n2 = LED_PER_M * METROS[2], n3 = LED_PER_M * METROS[3];
  TRAMO[2] = {0, n2, false};
  TRAMO[3] = {n2, n3, false};
  TRAMO[1] = {n2 + n3, n1, true};
  NG = n1 + n2 + n3;
  G_PLANTA[2] = 0; G_PLANTA[3] = n2; G_PLANTA[1] = NG - 1;
  nLeds = min(TRAMO[ESQUINA].n, N_LEDS_MAX);

  for (int i = 0; i < N_HOJAS; i++) hojas[i].pin = HOJA_PINS[i];
  prefs.begin("raices", true);
  caidaPct = constrain(prefs.getInt("caida", CAIDA_DEF), CAIDA_MIN, CAIDA_MAX);
  prefs.end();
  touchRatio = 1.0f - caidaPct / 100.0f;
  for (int i = 0; i < 5; i++) for (int j = 0; j < 4; j++) vistos[i][j] = 0xFFFF;

  Serial.println();
  Serial.println("==============================================");
  Serial.printf(" Biomechanics x LUSH - RAICES  %s\n", FW_VERSION);
  Serial.printf(" Planta %d · %d LEDs · camino g %d..%d de %d · DHT %s · repetidor %s\n",
                ESQUINA, nLeds, TRAMO[ESQUINA].g0, TRAMO[ESQUINA].g0 + nLeds - 1, NG, CON_DHT ? "SI" : "no", REPETIDOR ? "SI" : "no");
  Serial.printf(" Tira: %s · limite %d mA\n", TIRA_POR_USB ? "desde el USB-C/VIN" : "fuente 5 V 10 A", MAX_MA);
  Serial.println(" Consola: b recalibrar · + / - sensibilidad · i info · e booth · t pines touch");
  Serial.println("==============================================");

#if CON_DHT
  dht.begin();
#endif
  touchSetCycles(TOUCH_MEASURE, TOUCH_SLEEP);

  FastLED.addLeds<WS2812B, PIN_LED, GRB>(leds, nLeds);
  FastLED.setDither(0);
  FastLED.setBrightness(0);
  FastLED.clear(true);
  for (int i = 0; i < nLeds; i++) hcur[i] = hueEn(gDeLocal(i), palNueva);

  iniciarEspNow();
  startCalibration();
  xTaskCreatePinnedToCore(tareaSensores, "sensores", 6144, nullptr, 1, nullptr, 0);
}

void loop() {
  static unsigned long tFrame = 0, tPrint = 0, tMant = 0, tPlanta = 0;
  unsigned long now = millis();
  readConsole();
  procesarMensajes();

  // toques propios → destello por el camino + aviso a todas
  bool ambas = hojas[0].touched && hojas[1].touched;
  for (int i = 0; i < N_HOJAS; i++) {
    while (hojas[i].eventos) {
      hojas[i].eventos = hojas[i].eventos - 1;
      if (!sw(SW_TACTO)) continue;
      Msg m = {};
      m.tipo = MSG_RAFAGA; m.origen = ESQUINA; m.hoja = ambas ? 3 : i + 1; m.n = 12;
      m.seed = (uint16_t)esp_random(); m.brillo = 255; m.hue = hueDestello(ESQUINA, m.hoja);
      lanzarRuta(m.origen, m.hoja, m.hue, m.seed, m.n, 1.0f);
      enviar(m);
    }
  }
  if (now - tMant >= MANTIENE_MS) {              // mientras la mano sigue, sigue saliendo corriente
    tMant = now;
    for (int i = 0; i < N_HOJAS; i++) {
      if (!hojas[i].touched || !sw(SW_TACTO)) continue;
      Msg m = {};
      m.tipo = MSG_RAFAGA; m.origen = ESQUINA; m.hoja = ambas ? 3 : i + 1; m.n = 3;
      m.seed = (uint16_t)esp_random(); m.brillo = 170; m.hue = hueDestello(ESQUINA, m.hoja);
      lanzarRuta(m.origen, m.hoja, m.hue, m.seed, m.n, m.brillo / 255.0f);
      enviar(m);
    }
  }
  if (now - tPlanta >= PLANTA_MS) {              // estado de esta planta para las otras y el booth
    tPlanta = now;
    Msg m = {};
    m.tipo = MSG_PLANTA;
    m.cond1 = (int8_t)(hojas[0].condRel * 100); m.cond2 = (int8_t)(hojas[1].condRel * 100);
    m.tocadas = (hojas[0].touched ? 1 : 0) | (hojas[1].touched ? 2 : 0);
    m.toques = (uint16_t)touchesN;
    m.temp10 = hayAire() && CON_DHT ? (int16_t)(tempC * 10) : -999;
    m.hum = hayAire() ? (uint8_t)humRH : 0;
    enviar(m);
  }
  if (now - tPrint >= 10000) { tPrint = now; printStatus(); }

  if (now - tFrame >= 16) {
    float dt = (now - tFrame) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    tFrame = now;
    render(dt);
    FastLED.show();
  }
}
