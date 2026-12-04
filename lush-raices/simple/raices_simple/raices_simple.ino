// =====================================================================
//  Biomechanics × LUSH · RAÍCES DE LUZ · SIMPLE  (solo color)
//
//  El mismo código para TODOS los ESP32. Sin hojas, sin DHT.
//  · El ESP32 que va por USB al PC recibe los colores del Launchpad
//    (script raices_simple.py) y los reparte por radio (ESP-NOW).
//  · Los ESP32 del techo reciben por radio y pintan su tira.
//  · Si un ESP32 tiene tira Y está conectado al PC, hace las dos cosas.
//  Sin PC, cada tira prende sola en ámbar respirando.
//
//  Placa «ESP32 Dev Module», core esp32 2.0.17, librería FastLED.
//  Tira: verde (DIN) a D16, GND común. Monitor Serie a 115200.
//
//  ORDEN DEL PC (una línea):  C tono sat valor efecto velocidad brillo
//    tono/sat/valor 0-255 · efecto 0-7 · velocidad 1-8 · brillo 0-255
//    efectos: 0 fijo · 1 respira · 2 ola · 3 arcoíris · 4 chispas
//             5 latido · 6 cometa · 7 apagar
// =====================================================================

// ============== LO ÚNICO QUE CAMBIA ENTRE PLACAS ==============
#define LEDS          300  // 300 = tira de 5 m · 120 = tira de 2 m · 0 = sin tira (solo antena junto al PC)
#define TIRA_POR_USB  1    // 1 = tira desde el VIN/USB-C (máx 400 mA) · 0 = tira con fuente 5 V 10 A
// ===============================================================

#define PIN_TIRA  16
#define CANAL     1

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_arduino_version.h>
#include <FastLED.h>

#define N_BUF (LEDS > 0 ? LEDS : 1)

struct __attribute__((packed)) Estado {
  uint8_t m1, m2, h, s, v, efecto, vel, brillo;
};
Estado est = {'S', '1', 20, 220, 255, 1, 3, 120};   // al encender: ámbar respirando
Estado nuevo;
volatile bool hayNuevo = false;
bool soyEmisor = false, espNowOk = false;
unsigned long tEnvio = 0, tCuadro = 0;
const uint8_t BC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

CRGB leds[N_BUF], obj[N_BUF];
uint8_t chispa[N_BUF];
float brilloAct = 0;
const float VEL[9] = {0, .25f, .4f, .6f, .85f, 1.15f, 1.6f, 2.2f, 3.0f};

void alRecibirDatos(const uint8_t *d, int len) {
  if (len != (int)sizeof(Estado) || d[0] != 'S' || d[1] != '1') return;
  memcpy(&nuevo, d, sizeof(Estado));
  hayNuevo = true;
}
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void alRecibir(const esp_now_recv_info_t *info, const uint8_t *d, int len) { alRecibirDatos(d, len); }
#else
void alRecibir(const uint8_t *mac, const uint8_t *d, int len) { alRecibirDatos(d, len); }
#endif

void enviar() {
  if (espNowOk) esp_now_send(BC, (const uint8_t *)&est, sizeof(est));
}

void orden(char *l) {
  if (l[0] == 'C') {
    int v[6];
    if (sscanf(l + 1, "%d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
      Serial.println("# C mal formada");
      return;
    }
    est.h = constrain(v[0], 0, 255); est.s = constrain(v[1], 0, 255); est.v = constrain(v[2], 0, 255);
    est.efecto = constrain(v[3], 0, 7); est.vel = constrain(v[4], 1, 8); est.brillo = constrain(v[5], 0, 255);
    soyEmisor = true;
    enviar();
    tEnvio = millis();
  } else if (l[0] == '?') {
    Serial.printf("# SIMPLE 1.0 · %d LED · MAC %s · esp-now %s · %s\n", LEDS, WiFi.macAddress().c_str(),
                  espNowOk ? "OK" : "FALLA", soyEmisor ? "conectado al PC" : "escuchando");
  }
}

void dibujar(unsigned long ms) {
  float k = VEL[constrain(est.vel, 1, 8)];
  float t = ms / 1000.0f * k;
  CRGB base = CHSV(est.h, est.s, est.v);
  switch (est.efecto) {
    case 0:  // fijo
      fill_solid(obj, LEDS, base);
      break;
    case 1: {  // respira
      float a = 0.2f + 0.8f * (0.5f + 0.5f * sinf(t * 2.0f));
      for (int i = 0; i < LEDS; i++) { obj[i] = base; obj[i].nscale8(a * 255); }
      break;
    }
    case 2:  // ola que recorre la tira
      for (int i = 0; i < LEDS; i++) {
        float w = 0.5f + 0.5f * sinf(i * 0.06f - t * 3.0f);
        obj[i] = base; obj[i].nscale8((0.12f + 0.88f * w * w) * 255);
      }
      break;
    case 3:  // arcoíris que avanza, partiendo del tono elegido
      for (int i = 0; i < LEDS; i++) obj[i] = CHSV(est.h + i * 2 + (uint8_t)(t * 40), est.s, est.v);
      break;
    case 4: {  // chispas sobre el color
      CRGB fondo = base; fondo.nscale8(50);
      CRGB brillo = CHSV(est.h, est.s / 3, 255);
      int nuevas = LEDS / 100 + 1;
      for (int n = 0; n < nuevas; n++) if (random8() < 18 * k) chispa[random16(LEDS)] = 255;
      uint8_t baja = constrain((int)(6 * k) + 2, 2, 40);
      for (int i = 0; i < LEDS; i++) {
        chispa[i] = qsub8(chispa[i], baja);
        obj[i] = blend(fondo, brillo, chispa[i]);
      }
      break;
    }
    case 5: {  // latido: doble golpe, 60 lpm con velocidad 5
      float f = t - floorf(t);
      float a = expf(-f * 14.0f);
      if (f > 0.18f) a += 0.6f * expf(-(f - 0.18f) * 14.0f);
      a = 0.12f + 0.88f * min(a, 1.0f);
      for (int i = 0; i < LEDS; i++) { obj[i] = base; obj[i].nscale8(a * 255); }
      break;
    }
    case 6: {  // cometa con cola
      float pos = fmodf(t * 60.0f, LEDS + 40.0f);
      for (int i = 0; i < LEDS; i++) {
        float d = pos - i, a = 0.06f;
        if (d >= 0 && d < 40) { float c = 1.0f - d / 40.0f; a = max(a, c * c); }
        obj[i] = base; obj[i].nscale8(a * 255);
      }
      break;
    }
    default:  // 7 apagar
      fill_solid(obj, LEDS, CRGB::Black);
  }
  for (int i = 0; i < LEDS; i++) nblend(leds[i], obj[i], 50);   // todo cambio llega suave
  brilloAct += (est.brillo - brilloAct) * 0.06f;
  FastLED.setBrightness((uint8_t)brilloAct);
  FastLED.show();
}

void setup() {
  Serial.begin(115200);
  delay(200);
  if (LEDS > 0) {
    FastLED.addLeds<WS2812B, PIN_TIRA, GRB>(leds, LEDS);
    FastLED.setMaxPowerInVoltsAndMilliamps(5, TIRA_POR_USB ? 400 : 5000);
    FastLED.clear(true);
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(CANAL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  if (esp_now_init() == ESP_OK) {
    esp_now_register_recv_cb(alRecibir);
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BC, 6);
    peer.channel = CANAL;
    peer.encrypt = false;
    espNowOk = esp_now_add_peer(&peer) == ESP_OK;
  }
  Serial.printf("# SIMPLE 1.0 · %d LED · MAC %s · esp-now %s\n", LEDS, WiFi.macAddress().c_str(), espNowOk ? "OK" : "FALLA");
}

void loop() {
  static char linea[64];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { if (n) { linea[n] = 0; orden(linea); n = 0; } }
    else if (n < sizeof(linea) - 1) linea[n++] = c;
  }
  if (hayNuevo) {
    hayNuevo = false;
    if (!soyEmisor) est = nuevo;
  }
  if (soyEmisor && millis() - tEnvio >= 300) { tEnvio = millis(); enviar(); }   // repite por si se pierde un mensaje
  if (LEDS > 0 && millis() - tCuadro >= 16) { tCuadro = millis(); dibujar(tCuadro); }
}
