// =====================================================================
//  Biomechanics · TALLER GARDEN · ESP32 USB-C
//
//  Firmware único para todas las plantas del taller. Nadie edita código:
//  la red Wi-Fi, el código de planta, la clave de la placa y la calibración
//  del suelo se ingresan desde el celular en un portal que sirve el propio
//  ESP32 (sin internet, sin IA). Los datos se guardan en la memoria flash.
//
//  Sensores (misma lógica que monstera1_garden, sin tira LED):
//    - Humedad de suelo (capacitivo v1.2 / v2.0)  AOUT -> GPIO 34 · VCC 3V3 · GND
//    - DHT22 (temp. y humedad del aire)           OUT  -> GPIO 25 · + 3V3 · - GND
//                                                 (+ 10 kΩ entre GPIO 25 y 3V3 si el módulo no la trae)
//    - Hoja: electrodo ECG + caimán               ->  GPIO 4 (touch). Sin resistencia.
//      De la misma lectura salen el TOQUE (caída rápida) y la CONDUCTIVIDAD
//      (deriva lenta contra el promedio propio de la planta, -1..+1).
//
//  Envío: HTTPS directo a la web (Supabase RPC jardin_planta_lectura),
//  cada 30 s y además al instante cuando tocan la hoja.
//
//  PORTAL DE CONFIGURACIÓN
//    Se abre solo si la placa no tiene red guardada o no logra conectarse.
//    También: mantener apretado BOOT 3 s, o escribir "p" en el Monitor Serie.
//    Red que aparece en el celular: "biomechanics-<código>"  clave: "biomechanics"
//    Página: se abre sola, o entrar a 192.168.4.1
//    Arriba muestra los sensores en vivo (suelo, aire, hoja) para comprobar el cableado
//    antes de escribir la red: /vivo entrega las lecturas en JSON, la página las pide cada 1 s.
//
//  Archivos: taller_garden.ino + portal_estilo.h (misma carpeta)
//  Librerías: WiFiManager (tzapu, 2.0.17 o más nueva) · DHT sensor library · Adafruit Unified Sensor
//  Placa en el IDE: "ESP32 Dev Module". Monitor Serie a 115200.
//  Monitor Serie: b calibrar tacto · + / - sensibilidad · i info · t pines touch · p portal · r reiniciar
// =====================================================================

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <DHT.h>
#include <time.h>
#include <esp_arduino_version.h>   // ESP_ARDUINO_VERSION_*: funciona en el core 2.x y 3.x
#include "portal_estilo.h"   // estilo biomechanics.cl, fuentes embebidas

#define FW_VERSION "taller 1.3"

// ---------- Destino (lo completa quien compila el .bin) ----------
#define SUPABASE_URL      "https://cjevhfyjqcblkulnkqjv.supabase.co/rest/v1/rpc/jardin_planta_lectura"
#define SUPABASE_ANON_KEY "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6ImNqZXZoZnlqcWNibGt1bG5rcWp2Iiwicm9sZSI6ImFub24iLCJpYXQiOjE3Nzg5NjU0NzAsImV4cCI6MjA5NDU0MTQ3MH0.IxEosYc2ianO_UEp9E_bUHiDIFm1mu22viYPIx9ruHU"   // público: el mismo de public/jardin/index.html
const char *TZ_CHILE = "<-04>4<-03>,M9.1.6/24,M4.1.6/24";

// ---------- Portal ----------
#define AP_CLAVE          "biomechanics"   // clave de la red del portal (mín. 8 caracteres)
#define PORTAL_TIMEOUT_S  300              // 5 min sin uso: cierra el portal y reintenta la red
#define BOOT_PIN          0
#define BOOT_HOLD_MS      3000

// ---------- Cada cuánto envía ----------
#define SEND_MS        30000UL   // envío periódico
#define MIN_GAP_MS      2500UL   // el servidor descarta lo que llegue a < 2 s del anterior
#define DHT_MS          3000UL   // el DHT22 no lee más rápido que cada 2 s
#define PRINT_MS       10000UL

// ---------- Pines ----------
#define PIN_SOIL  34          // ADC1: funciona con Wi-Fi encendido
#define PIN_DHT   25
#define PIN_LEAF   4          // T0
#define DHT_TYPE  DHT22

// ---------- Suelo (valores por defecto; se cambian en el portal) ----------
#define SOIL_DRY_DEF  2800
#define SOIL_WET_DEF  1200

// ---------- Tacto y conductividad (igual que monstera1_garden) ----------
#define TOUCH_RATIO     0.85f     // toque = lectura < base × 0.85
#define TOUCH_STUCK_MS  8000
#define CALIB_MS        2500
#define COND_SPAN       0.06f     // 6 % de desviación del promedio = escala completa
#define COND_RATE       0.05f     // qué tan lento sigue a la planta (tau ≈ 20 s)
#define COND_GUARDA_MS  3000UL    // tras un toque, no se mide: eso es una mano
#define MEMORIA_MIN     20        // minutos del promedio lento

// ---------- Fase del día (para la visualización conjunta) ----------
// arco = fracción del día local (0 = medianoche). Todas las plantas comparten la misma fase.
const char *FASE_NOMBRE[5] = {"apertura", "despertar", "pleno", "descenso", "brasa"};

// =====================================================================
Preferences prefs;
WiFiManager wm;
DHT dht(PIN_DHT, DHT_TYPE);

// configuración guardada
char cfgSlug[16]  = "";
char cfgToken[12] = "";
int  soilDry = SOIL_DRY_DEF, soilWet = SOIL_WET_DEF;
bool guardarPendiente = false;

// hoja
struct Hoja {
  float raw = 0, base = -1, rawMin = 1e9, rawMax = 0;
  bool touched = false;
  uint8_t onCnt = 0, offCnt = 0;
  unsigned long since = 0;
  double calSum = 0;
  uint32_t calN = 0;
} hoja;
float touchRatio = TOUCH_RATIO;
unsigned long calibUntil = 0, lastTouchMs = 0;
uint32_t touchesN = 0;
bool toquePendiente = false;
// La hoja marca 0 (o casi) aun calibrada: cable a GND, pin equivocado o el core. No se recalibra sola
// en bucle: se avisa, y «recalibrar» (o «b») lo intenta otra vez.
bool hojaCero = false, hojaCalibrada = false;
#define HOJA_MIN  5

// suelo y aire
int   soilRaw = 0;
float soilPct = 0;
float tempC = NAN, humRH = NAN;
uint32_t dhtFails = 0;

// conductividad
float memCond = NAN, condRel = 0;

// envío
unsigned long lastSendMs = 0;
uint32_t envOk = 0, envFail = 0;
String ultimoError = "";

// =====================================================================
// Utilidades
// =====================================================================
float approach(float cur, float target, float k) { if (k > 1) k = 1; return cur + (target - cur) * k; }

float soilNorm(int raw) {
  if (soilDry == soilWet) return 0;
  return constrain((soilDry - raw) / (float)(soilDry - soilWet), 0.0f, 1.0f) * 100.0f;
}

float leafLevel() {
  if (hoja.base <= 0 || calibUntil) return 0;
  return constrain((hoja.base - hoja.raw) / (hoja.base * 0.5f), 0.0f, 1.0f);
}

bool slugValido(const char *s) {          // fv- + 4 de [a-z0-9]
  if (strlen(s) != 7 || strncmp(s, "fv-", 3) != 0) return false;
  for (int i = 3; i < 7; i++) if (!(islower(s[i]) || isdigit(s[i]))) return false;
  return true;
}

bool tokenValido(const char *s) {         // 8 de "abcdefghjkmnpqrstuvwxyz23456789"
  static const char *ok = "abcdefghjkmnpqrstuvwxyz23456789";
  if (strlen(s) != 8) return false;
  for (int i = 0; i < 8; i++) if (!strchr(ok, s[i])) return false;
  return true;
}

// minúsculas y sin espacios: en el celular es fácil que se cuele una mayúscula
void limpiar(char *s) {
  char *w = s;
  for (char *r = s; *r; r++) if (*r != ' ') *w++ = tolower(*r);
  *w = 0;
}

float arco01() {
  struct tm t;
  if (getLocalTime(&t, 0)) return (t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec) / 86400.0f;
  return (millis() / 1000UL % 86400UL) / 86400.0f;
}

const char *faseNombre() { return FASE_NOMBRE[(int)constrain((int)(arco01() * 5.0f), 0, 4)]; }

void startCalibration() {
  calibUntil = millis() + CALIB_MS;
  if (calibUntil == 0) calibUntil = 1;
  hoja.calSum = 0; hoja.calN = 0;
  Serial.println("[tacto] calibrando: NO toques la planta 2,5 s...");
}

// =====================================================================
// Configuración guardada
// =====================================================================
void cargarConfig() {
  prefs.begin("taller", true);
  prefs.getString("slug", cfgSlug, sizeof(cfgSlug));
  prefs.getString("token", cfgToken, sizeof(cfgToken));
  soilDry = prefs.getInt("seco", SOIL_DRY_DEF);
  soilWet = prefs.getInt("mojado", SOIL_WET_DEF);
  prefs.end();
}

void guardarConfig() {
  prefs.begin("taller", false);
  prefs.putString("slug", cfgSlug);
  prefs.putString("token", cfgToken);
  prefs.putInt("seco", soilDry);
  prefs.putInt("mojado", soilWet);
  prefs.end();
}

// =====================================================================
// Portal
// =====================================================================
char bufSeco[8], bufMojado[8], bufLectura[96];
WiFiManagerParameter pEtiqueta("<h3 class=\"et\">biomechanics × taller</h3>");
WiFiManagerParameter pSlug("slug", "Código de planta (ej. fv-k7f3)", "", 8);
WiFiManagerParameter pToken("token", "Clave de la placa (8 letras/números)", "", 9);
WiFiManagerParameter pLectura(bufLectura);   // texto: lectura actual del suelo
WiFiManagerParameter pSeco("seco", "Suelo seco (sensor al aire)", "", 6);
WiFiManagerParameter pMojado("mojado", "Suelo mojado (sensor en agua)", "", 6);

void alGuardar() { guardarPendiente = true; }

// ---------- Sensores en vivo en la primera página del portal ----------
// Sirve para comprobar el cableado desde el celular: tocar la hoja, soplar al DHT22, mojar el sensor.
// La hoja usa la misma lógica que el ciclo normal (leerHoja, como en monstera1_garden): al abrir la página
// calibra su basal 2,5 s sin manos, y la página muestra «calibrando», el basal y los toques. «recalibrar»
// vuelve a medir el basal sin computador (lo mismo que «b» por el cable).
const char PORTAL_VIVO[] PROGMEM = R"BM(<div class="msg" id="vivo"><h3 class="et">tu placa en vivo</h3>
<p>suelo · pin 34<br><b id="vs">…</b></p><p>aire · pin 25<br><b id="va">…</b></p><p id="hp">hoja<br><b id="vh">…</b><br><span id="hb" style="opacity:.6;font-size:11px"></span></p>
<button type="button" class="D" id="cal" style="margin:0 0 8px">recalibrar hoja</button>
<p style="opacity:.6;font-size:11px">toca la hoja, sopla al DHT22: los números deben moverse.</p></div>
<script>(function(){function $(i){return document.getElementById(i)}function f(){fetch('/vivo').then(function(r){return r.json()}).then(function(d){
$('vs').textContent=(d.suelo<50||d.suelo>4050)?'sin señal: revisa AOUT en 34 y VCC en 3V3':d.pct+' % (lectura '+d.suelo+')';
$('va').textContent=d.temp===null?'sin lectura: revisa OUT en 25 y + en 3V3':d.temp+' °C · '+d.hum+' %';
$('hp').firstChild.textContent='hoja · pin '+d.pin;
if(d.cal){$('vh').textContent='calibrando: no toques la hoja';$('vh').style.color='#E6E7E8';$('hb').textContent='aprendiendo su basal…'}
else if(d.cero){$('vh').textContent='la hoja marca 0: revisa el core o el cable del pin '+d.pin;$('vh').style.color='#C23B22';$('hb').textContent='aprieta «recalibrar hoja» para intentar otra vez'}
else if(d.hoja<5){$('vh').textContent='sin señal: revisa el cable del pin '+d.pin+' (¿toca GND?)';$('vh').style.color='#C23B22';$('hb').textContent=''}
else{$('vh').textContent=(d.toca?'TOQUE · ':'')+'lectura '+d.hoja;$('vh').style.color=d.toca?'#A8C800':'';$('hb').textContent='basal '+d.base+' · toque bajo '+d.umbral+' · toques '+d.toques}
}).catch(function(){})}
$('cal').onclick=function(){fetch('/calibrar').then(f)};f();setInterval(f,1000)})()</script>)BM";

void leerHoja();

void servirVivo() {
  int s = analogRead(PIN_SOIL);
  float t = dht.readTemperature(), h = dht.readHumidity();   // la librería repite la última si van < 2 s
  char tt[12], hh[12];
  if (isnan(t) || isnan(h)) { strcpy(tt, "null"); strcpy(hh, "null"); }
  else { dtostrf(t, 0, 1, tt); dtostrf(h, 0, 0, hh); }
  // mientras el portal está abierto el ciclo normal no corre: la hoja se lee aquí, con la misma lógica.
  // La primera vez que se abre la página (sin basal todavía) empieza la calibración de 2,5 s.
  // Solo una vez: si el basal salió 0, se avisa en vez de recalibrar en cada consulta.
  if (!hojaCalibrada && !calibUntil) startCalibration();
  for (int i = 0; i < 8; i++) { leerHoja(); delay(30); }
  char b[260];
  snprintf(b, sizeof(b),
           "{\"suelo\":%d,\"pct\":%.0f,\"temp\":%s,\"hum\":%s,\"pin\":%d,\"hoja\":%.0f,"
           "\"cal\":%s,\"cero\":%s,\"base\":%.0f,\"umbral\":%.0f,\"toca\":%s,\"toques\":%lu}",
           s, soilNorm(s), tt, hh, PIN_LEAF, hoja.raw,
           calibUntil ? "true" : "false", hojaCero ? "true" : "false", hoja.base, hoja.base * touchRatio,
           hoja.touched ? "true" : "false", (unsigned long)touchesN);
  wm.server->sendHeader("Cache-Control", "no-store");
  wm.server->send(200, "application/json", b);
}

void servirCalibrar() {
  startCalibration();
  wm.server->send(200, "application/json", "{\"ok\":true}");
}

void rutasPortal() {
  wm.server->on("/vivo", servirVivo);
  wm.server->on("/calibrar", servirCalibrar);
}

void prepararPortal() {
  snprintf(bufSeco, sizeof(bufSeco), "%d", soilDry);
  snprintf(bufMojado, sizeof(bufMojado), "%d", soilWet);
  snprintf(bufLectura, sizeof(bufLectura),
           "<p>Lectura actual del suelo: <b>%d</b> (al abrir esta página)</p>", analogRead(PIN_SOIL));
  pSlug.setValue(cfgSlug, 8);
  pToken.setValue(cfgToken, 9);
  pSeco.setValue(bufSeco, 6);
  pMojado.setValue(bufMojado, 6);
}

void aplicarPortal() {
  if (!guardarPendiente) return;
  guardarPendiente = false;
  char s[16], t[12];
  strlcpy(s, pSlug.getValue(), sizeof(s));   limpiar(s);
  strlcpy(t, pToken.getValue(), sizeof(t));  limpiar(t);
  if (slugValido(s)) strlcpy(cfgSlug, s, sizeof(cfgSlug));
  else Serial.printf("[portal] código de planta \"%s\" no es válido (fv- y 4 letras/números)\n", s);
  if (tokenValido(t)) strlcpy(cfgToken, t, sizeof(cfgToken));
  else Serial.printf("[portal] clave de la placa \"%s\" no es válida (8 caracteres)\n", t);
  int sd = atoi(pSeco.getValue()), sw = atoi(pMojado.getValue());
  if (sd > 0 && sd <= 4095 && sw >= 0 && sw < sd) { soilDry = sd; soilWet = sw; }
  guardarConfig();
  Serial.printf("[portal] guardado: planta %s · suelo seco %d mojado %d\n", cfgSlug, soilDry, soilWet);
}

String nombreAP() {
  if (cfgSlug[0]) return String("biomechanics-") + cfgSlug;
  char id[8];
  snprintf(id, sizeof(id), "%04X", (uint16_t)(ESP.getEfuseMac() >> 32));
  return String("biomechanics-") + id;
}

void abrirPortal() {
  Serial.printf("[portal] abierto: conéctate a la red \"%s\" (clave \"%s\") y entra a 192.168.4.1\n",
                nombreAP().c_str(), AP_CLAVE);
  prepararPortal();
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  bool ok = wm.startConfigPortal(nombreAP().c_str(), AP_CLAVE);
  aplicarPortal();
  toquePendiente = false;                 // los toques de prueba en el portal no van a la web
  Serial.println(ok ? "[portal] cerrado: conectado a la red" : "[portal] cerrado sin conexión: sigo intentando");
}

void configurarWiFiManager() {
  wm.setCustomHeadElement(PORTAL_HEAD);
  wm.setTitle("Tu planta");
  wm.setShowInfoUpdate(false);
  wm.setCustomMenuHTML(PORTAL_VIVO);      // sensores en vivo arriba del botón «Configure WiFi»
  wm.setWebServerCallback(rutasPortal);
  wm.addParameter(&pEtiqueta);
  wm.addParameter(&pSlug);
  wm.addParameter(&pToken);
  wm.addParameter(&pLectura);
  wm.addParameter(&pSeco);
  wm.addParameter(&pMojado);
  wm.setSaveParamsCallback(alGuardar);
  wm.setSaveConfigCallback(alGuardar);
  wm.setBreakAfterConfig(true);           // guarda los campos aunque la red falle
  std::vector<const char *> menu = {"custom", "wifi", "exit"};
  wm.setMenu(menu);
  wm.setConnectTimeout(20);
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
}

void revisarBoot() {
  static unsigned long desde = 0;
  if (digitalRead(BOOT_PIN) == LOW) {
    if (!desde) desde = millis();
    else if (millis() - desde > BOOT_HOLD_MS) { desde = 0; abrirPortal(); }
  } else desde = 0;
}

// =====================================================================
// Sensores
// =====================================================================
void leerHoja() {
  int r = touchRead(PIN_LEAF);
  hoja.raw = hoja.raw == 0 ? r : hoja.raw * 0.6f + r * 0.4f;
  hoja.rawMin = min(hoja.rawMin, hoja.raw); hoja.rawMax = max(hoja.rawMax, hoja.raw);

  if (calibUntil) {
    hoja.calSum += hoja.raw; hoja.calN++; hoja.touched = false; hoja.onCnt = 0;
    if ((long)(millis() - calibUntil) >= 0) {
      calibUntil = 0;
      hoja.base = hoja.calN ? hoja.calSum / hoja.calN : -1;
      hojaCalibrada = true;
      hojaCero = hoja.base < HOJA_MIN;
      if (hojaCero) Serial.printf("[tacto] la hoja marca %.0f: revisa el core o el cable (pin %d). 't' prueba todos los pines touch\n", hoja.base, PIN_LEAF);
      else Serial.printf("[tacto] listo: base %.0f  umbral %.0f\n", hoja.base, hoja.base * touchRatio);
    }
    return;
  }
  if (hoja.base < HOJA_MIN) return;

  bool below = hoja.raw < hoja.base * touchRatio;
  if (below) { hoja.offCnt = 0; if (hoja.onCnt < 255) hoja.onCnt++; }
  else       { hoja.onCnt = 0;  if (hoja.offCnt < 255) hoja.offCnt++; }

  if (!hoja.touched && hoja.onCnt >= 2) {
    hoja.touched = true; hoja.since = millis();
    touchesN++; lastTouchMs = millis();
    toquePendiente = true;
    Serial.printf("[hoja] TOQUE  lectura %.0f / base %.0f\n", hoja.raw, hoja.base);
  }
  if (hoja.touched && hoja.offCnt >= 5) { hoja.touched = false; Serial.println("[hoja] suelta"); }
  if (hoja.touched && millis() - hoja.since > TOUCH_STUCK_MS) {
    Serial.printf("[hoja] %d s \"tocando\": corrijo la base %.0f -> %.0f\n", TOUCH_STUCK_MS / 1000, hoja.base, hoja.raw);
    hoja.base = hoja.raw; hoja.touched = false; hoja.onCnt = 0;
  }
  if (!hoja.touched && !below) {
    float k = hoja.raw > hoja.base * 1.1f ? 0.05f : 0.005f;
    hoja.base = hoja.base * (1 - k) + hoja.raw * k;
  }
}

void actualizarConductividad(float dt) {
  float k = dt / (MEMORIA_MIN * 60.0f);
  if (k > 1) k = 1;
  bool manoEncima = hoja.touched || (millis() - lastTouchMs < COND_GUARDA_MS);
  if (hoja.raw > 0 && !calibUntil && !manoEncima) {
    if (isnan(memCond)) memCond = hoja.raw; else memCond += (hoja.raw - memCond) * k;
    float rel = constrain((memCond - hoja.raw) / (memCond * COND_SPAN), -1.0f, 1.0f);
    condRel = approach(condRel, rel, dt * COND_RATE);
  }
}

void leerDht() {
  float t = dht.readTemperature(), h = dht.readHumidity();
  bool ok = !isnan(t) && !isnan(h) && t > -30 && t < 70 && h >= 0 && h <= 100;
  if (ok) { tempC = t; humRH = h; }
  else {
    tempC = NAN; humRH = NAN;
    dhtFails++;
    if (dhtFails % 10 == 1) Serial.println("[dht] sin lectura (¿OUT en GPIO 25? ¿+ en 3V3? ¿resistencia?)");
  }
}

// =====================================================================
// Envío a la web
// =====================================================================
void enviar(bool toque) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!cfgSlug[0] || !cfgToken[0]) {
    static unsigned long aviso = 0;
    if (millis() - aviso > 60000UL) { aviso = millis(); Serial.println("[web] falta código de planta o clave: abre el portal (BOOT 3 s)"); }
    return;
  }
  lastSendMs = millis();

  char temp[12], hum[12];
  if (isnan(tempC)) strcpy(temp, "null"); else dtostrf(tempC, 0, 1, temp);
  if (isnan(humRH)) strcpy(hum, "null"); else dtostrf(humRH, 0, 1, hum);

  char body[420];
  snprintf(body, sizeof(body),
           "{\"p_slug\":\"%s\",\"p_token\":\"%s\",\"p_datos\":{"
           "\"suelo\":%.1f,\"suelo_raw\":%d,\"temp\":%s,\"hum_aire\":%s,"
           "\"hoja1\":%.3f,\"cond\":%.2f,\"toques\":%lu,\"toque\":%s,"
           "\"fase\":\"%s\",\"arco\":%.3f,\"rssi\":%d,\"fw\":\"%s\"}}",
           cfgSlug, cfgToken, soilPct, soilRaw, temp, hum,
           leafLevel(), condRel, (unsigned long)touchesN, toque ? "true" : "false",
           faseNombre(), arco01(), (int)WiFi.RSSI(), FW_VERSION);

  WiFiClientSecure cli;
  cli.setInsecure();                       // aceptado para el taller
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(cli, SUPABASE_URL)) { envFail++; ultimoError = "begin"; return; }
  http.addHeader("apikey", SUPABASE_ANON_KEY);
  http.addHeader("Authorization", "Bearer " SUPABASE_ANON_KEY);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST((uint8_t *)body, strlen(body));
  String resp = code > 0 ? http.getString() : "";
  http.end();

  if (code != 200) {
    envFail++; ultimoError = "http " + String(code);
    Serial.printf("[web] error %d %s\n", code, resp.c_str());
    return;
  }
  if (resp.indexOf("\"ok\":true") >= 0) { envOk++; ultimoError = ""; return; }

  envFail++;
  if (resp.indexOf("\"clave\"") >= 0 || resp.indexOf("\"revocada\"") >= 0) {
    ultimoError = resp.indexOf("\"clave\"") >= 0 ? "clave" : "revocada";
    Serial.printf("[web] la web rechazó la placa (%s): revisa código de planta y clave en el portal\n", ultimoError.c_str());
    abrirPortal();
  } else if (resp.indexOf("\"lento\"") >= 0) {
    ultimoError = "lento";
  } else {
    ultimoError = resp;
    Serial.printf("[web] respuesta inesperada: %s\n", resp.c_str());
  }
}

// =====================================================================
// Consola
// =====================================================================
String coreVersion() {
#if defined(ESP_ARDUINO_VERSION_MAJOR)
  return String(ESP_ARDUINO_VERSION_MAJOR) + "." + ESP_ARDUINO_VERSION_MINOR + "." + ESP_ARDUINO_VERSION_PATCH;
#else
  return "?";
#endif
}

void printStatus() {
  Serial.println("------------------------------------------- TALLER GARDEN");
  Serial.printf("planta %s   wifi %s %d dBm   envíos ok %lu · fallidos %lu %s\n",
                cfgSlug[0] ? cfgSlug : "(sin código)",
                WiFi.status() == WL_CONNECTED ? WiFi.SSID().c_str() : "SIN CONEXION", (int)WiFi.RSSI(),
                (unsigned long)envOk, (unsigned long)envFail, ultimoError.c_str());
  Serial.printf("suelo  %.0f%%  (crudo %d · seco %d · mojado %d)\n", soilPct, soilRaw, soilDry, soilWet);
  if (isnan(tempC)) Serial.printf("aire   SIN LECTURA del DHT22 (GPIO %d, %lu fallos)\n", PIN_DHT, (unsigned long)dhtFails);
  else Serial.printf("aire   %.1f C  %.0f %%\n", tempC, humRH);
  if (calibUntil) Serial.println("hoja   CALIBRANDO...");
  else if (hojaCero) Serial.printf("hoja   MARCA %.0f: revisa el core o el cable (pin %d). 't' prueba todos los pines touch\n", hoja.raw, PIN_LEAF);
  else Serial.printf("hoja   lectura %.0f (entre %.0f y %.0f)  base %.0f  nivel %.2f  %s  toques %lu\n",
                     hoja.raw, hoja.rawMin, hoja.rawMax, hoja.base, leafLevel(),
                     hoja.touched ? "TOCANDO" : "libre", (unsigned long)touchesN);
  Serial.printf("cond   %+.2f (lectura %.0f vs promedio %.0f)   fase %s\n",
                condRel, hoja.raw, isnan(memCond) ? 0 : memCond, faseNombre());
  hoja.rawMin = 1e9; hoja.rawMax = 0;
}

// 't': lee todos los pines touch. Si TODOS dan 0, no es el cable: es el core o la placa.
// Si solo el de la hoja da 0, es su cable (o un corto a GND).
void probarTouch() {
  const uint8_t pines[] = {4, 0, 2, 15, 13, 12, 14, 27, 33, 32};
  Serial.printf("[touch] core %s · ", coreVersion().c_str());
  for (uint8_t p : pines) Serial.printf("D%d=%d  ", p, (int)touchRead(p));
  Serial.printf("\n[touch] suelo D%d = %d (analogRead)\n", PIN_SOIL, analogRead(PIN_SOIL));
}

void readConsole() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'b') startCalibration();
    else if (c == 'i') printStatus();
    else if (c == 't') probarTouch();
    else if (c == 'p') abrirPortal();
    else if (c == 'r') ESP.restart();
    else if (c == '+' || c == '-') {
      touchRatio = constrain(touchRatio + (c == '+' ? 0.02f : -0.02f), 0.5f, 0.98f);
      Serial.printf("[tacto] umbral = %.0f%% de la base (%s sensible)\n", touchRatio * 100, c == '+' ? "más" : "menos");
    }
  }
}

// =====================================================================
void setup() {
  Serial.begin(115200);
  delay(200);
  pinMode(BOOT_PIN, INPUT_PULLUP);
  cargarConfig();

  Serial.println();
  Serial.println("==============================================");
  Serial.println(" Biomechanics - TALLER GARDEN  " FW_VERSION);
  Serial.printf(" Planta: %s   Hoja GPIO %d · Suelo GPIO %d · DHT22 GPIO %d\n",
                cfgSlug[0] ? cfgSlug : "(sin código)", PIN_LEAF, PIN_SOIL, PIN_DHT);
  Serial.println(" Monitor Serie: b calibrar · + / - sensibilidad · i info · t pines touch · p portal · r reiniciar");
  Serial.printf(" Core esp32 %s\n", coreVersion().c_str());
  Serial.println(" Portal: mantener BOOT 3 s");
  Serial.println("==============================================");

  dht.begin();
  // explícito: en todos los cores (2.x, 3.x, 4.x) el suelo se lee de 0 a 4095
  analogReadResolution(12);
  soilRaw = analogRead(PIN_SOIL);
  soilPct = soilNorm(soilRaw);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  configurarWiFiManager();

  bool sinConfig = !cfgSlug[0] || !cfgToken[0];
  if (sinConfig) {
    abrirPortal();                        // primera vez: pedir todo
  } else {
    prepararPortal();
    // autoConnect abre el portal solo si no logra conectarse a la red guardada
    bool ok = wm.autoConnect(nombreAP().c_str(), AP_CLAVE);
    aplicarPortal();
    Serial.println(ok ? "[wifi] conectado" : "[wifi] sin conexión: sigo intentando sola");
  }
  WiFi.setAutoReconnect(true);
  configTzTime(TZ_CHILE, "pool.ntp.org", "time.google.com");
  startCalibration();
}

void loop() {
  static unsigned long tTouch = 0, tDht = 0, tSlow = 0, tPrint = 0;
  unsigned long now = millis();

  readConsole();
  revisarBoot();

  if (now - tTouch >= 30) {
    tTouch = now;
    leerHoja();
    soilRaw = analogRead(PIN_SOIL);
    soilPct = soilPct * 0.95f + soilNorm(soilRaw) * 0.05f;
  }
  if (now - tDht >= DHT_MS) { tDht = now; leerDht(); }
  if (now - tSlow >= 1000) {
    float dt = tSlow ? (now - tSlow) / 1000.0f : 1.0f;
    tSlow = now;
    actualizarConductividad(dt);
  }

  bool puede = now - lastSendMs >= MIN_GAP_MS;
  if (toquePendiente && puede) { toquePendiente = false; enviar(true); }
  else if (now - lastSendMs >= SEND_MS) enviar(false);

  if (now - tPrint >= PRINT_MS) { tPrint = now; printStatus(); }
}
