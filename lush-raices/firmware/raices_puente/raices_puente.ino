// =====================================================================
//  Biomechanics × LUSH · RAÍCES DE LUZ · PUENTE DEL BOOTH  (ESP32 #4)
//
//  Va conectado por USB al PC del booth. No tiene sensores ni tira:
//  es la antena. Recibe órdenes del PC por el puerto serie y las reparte
//  por ESP-NOW a las plantas. Lo que mandan las plantas lo devuelve al PC.
//
//  Placa «ESP32 Dev Module», core esp32 2.0.17. Sin librerías extra.
//  Puerto serie a 115200. Guía: LEEME_ESPNOW.md
//
//  ÓRDENES DEL PC (una por línea)
//    S esc offDeg mezcla olaSeq olaOrigen olaMs brillo energia suave sw bpm10
//    L fuerza            latido (0-255)
//    D planta            destello a mano desde la planta 1, 2 o 3
//    ?                   el puente dice quién es
//  LO QUE DEVUELVE AL PC
//    R origen hoja       tocaron una planta
//    P planta cond1 cond2 tocadas toques temp10 hum
//    # ...               mensajes para leer (se ignoran en la app)
// =====================================================================

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_arduino_version.h>

#define CANAL_ESPNOW  1
#define REENVIO_MS    500UL     // repite el último estado aunque el PC no mande nada nuevo

enum : uint8_t { MSG_RAFAGA = 1, MSG_PLANTA = 2, MSG_ESTADO = 3, MSG_LATIDO = 4 };
struct __attribute__((packed)) Msg {        // igual que en lush_raices.ino
  uint8_t m1, m2, tipo, emisor, ttl;
  uint16_t seq;
  uint8_t origen, hoja, hue, n;
  uint16_t seed;
  uint8_t brillo;
  int8_t cond1, cond2;
  uint8_t tocadas;
  uint16_t toques;
  int16_t temp10;
  uint8_t hum;
  uint8_t esc;
  int16_t offDeg;
  uint8_t mezcla;
  uint16_t olaSeq;
  uint8_t olaOrigen;
  uint16_t olaMs;
  uint8_t brilloG, energia, suave;
  uint16_t sw;
  uint16_t bpm10;
  uint8_t fuerza;
};
const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

bool espNowOk = false;
uint16_t miSeq = 0;
Msg estado = {};
bool hayEstado = false;
unsigned long tReenvio = 0;

#define COLA_RX 16
Msg rx[COLA_RX];
volatile uint8_t rxIn = 0, rxOut = 0;
uint16_t vistos[5][4];
uint8_t vistosI[5];
unsigned long ultimaPlanta[4] = {0, 0, 0, 0};

void alRecibirDatos(const uint8_t *data, int len) {
  if (len != (int)sizeof(Msg)) return;
  uint8_t sig = (rxIn + 1) % COLA_RX;
  if (sig == rxOut) return;
  memcpy(&rx[rxIn], data, sizeof(Msg));
  rxIn = sig;
}
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void alRecibir(const esp_now_recv_info_t *info, const uint8_t *data, int len) { alRecibirDatos(data, len); }
#else
void alRecibir(const uint8_t *mac, const uint8_t *data, int len) { alRecibirDatos(data, len); }
#endif

bool yaVisto(uint8_t emisor, uint16_t seq) {
  if (emisor > 4) return true;
  for (int i = 0; i < 4; i++) if (vistos[emisor][i] == seq) return true;
  vistos[emisor][vistosI[emisor]] = seq;
  vistosI[emisor] = (vistosI[emisor] + 1) % 4;
  return false;
}

void enviar(Msg &m) {
  if (!espNowOk) return;
  m.m1 = 'R'; m.m2 = '2'; m.emisor = 0; m.ttl = 1; m.seq = ++miSeq;
  esp_now_send(BROADCAST, (const uint8_t *)&m, sizeof(m));
}

void orden(char *l) {
  if (l[0] == 'S') {
    int v[11];
    if (sscanf(l + 1, "%d %d %d %d %d %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10]) != 11) {
      Serial.println("# S mal formada"); return;
    }
    estado.tipo = MSG_ESTADO;
    estado.esc = v[0]; estado.offDeg = v[1]; estado.mezcla = v[2]; estado.olaSeq = v[3]; estado.olaOrigen = v[4];
    estado.olaMs = v[5]; estado.brilloG = v[6]; estado.energia = v[7]; estado.suave = v[8]; estado.sw = v[9]; estado.bpm10 = v[10];
    hayEstado = true;
    enviar(estado);
    tReenvio = millis();
  } else if (l[0] == 'L') {
    Msg m = {}; m.tipo = MSG_LATIDO; m.fuerza = constrain(atoi(l + 1), 0, 255);
    enviar(m);
  } else if (l[0] == 'D') {
    int p = atoi(l + 1);
    if (p < 1 || p > 3) return;
    Msg m = {}; m.tipo = MSG_RAFAGA; m.origen = p; m.hoja = 1; m.n = 12; m.hue = 255; m.brillo = 255;
    m.seed = (uint16_t)esp_random();
    enviar(m);
  } else if (l[0] == '?') {
    Serial.printf("# PUENTE raices 2.0 · canal %d · MAC %s · esp-now %s\n", CANAL_ESPNOW, WiFi.macAddress().c_str(), espNowOk ? "OK" : "FALLA");
    for (int k = 1; k <= 3; k++) {
      if (ultimaPlanta[k]) Serial.printf("# planta %d: la escuché hace %lu ms\n", k, millis() - ultimaPlanta[k]);
      else Serial.printf("# planta %d: nunca la he escuchado\n", k);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  for (int i = 0; i < 5; i++) for (int j = 0; j < 4; j++) vistos[i][j] = 0xFFFF;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(CANAL_ESPNOW, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  if (esp_now_init() == ESP_OK) {
    esp_now_register_recv_cb(alRecibir);
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BROADCAST, 6);
    peer.channel = CANAL_ESPNOW;
    peer.encrypt = false;
    espNowOk = esp_now_add_peer(&peer) == ESP_OK;
  }
  Serial.printf("# PUENTE raices 2.0 · canal %d · MAC %s · esp-now %s\n", CANAL_ESPNOW, WiFi.macAddress().c_str(), espNowOk ? "OK" : "FALLA");
}

void loop() {
  static char linea[96];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { if (n) { linea[n] = 0; orden(linea); n = 0; } }
    else if (n < sizeof(linea) - 1) linea[n++] = c;
  }
  if (hayEstado && millis() - tReenvio >= REENVIO_MS) { tReenvio = millis(); enviar(estado); }

  while (rxOut != rxIn) {
    Msg m = rx[rxOut];
    rxOut = (rxOut + 1) % COLA_RX;
    if (m.m1 != 'R' || m.m2 != '2' || m.emisor == 0) continue;
    if (yaVisto(m.emisor, m.seq)) continue;
    if (m.emisor <= 3) ultimaPlanta[m.emisor] = millis();
    if (m.tipo == MSG_RAFAGA && m.brillo == 255) Serial.printf("R %d %d\n", m.origen, m.hoja);
    else if (m.tipo == MSG_PLANTA)
      Serial.printf("P %d %d %d %d %u %d %d\n", m.emisor, m.cond1, m.cond2, m.tocadas, (unsigned)m.toques, m.temp10, m.hum);
  }
}
