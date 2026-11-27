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

#define FW_VERSION "taller 1.6"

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
// La señal de la hoja: touchRead con más ciclos de medición y la suma de varias lecturas, para que
// quede en los cientos (con el electrodo en la hoja, unos 200 a 700) y no en un dígito. Con los
// valores por defecto del core (0x1000 ciclos, una lectura) la hoja marcaba ~7, y 1 punto de ruido
// ya era un toque. 0xFFFF ciclos = 16× más cuentas (~8 ms por lectura) y 4 lecturas sumadas = 64×.
#define TOUCH_MEASURE   0xFFFF    // ciclos de medición (el core usa 0x1000)
#define TOUCH_SLEEP     0x1000    // ciclos de espera entre mediciones (igual que el core)
#define TOUCH_MUESTRAS  4         // lecturas sumadas por cada valor de la señal
#define HOJA_MS         50        // cada cuánto se lee la hoja (cada lectura toma ~33 ms)
// El toque es aparte de la señal: tocada / no tocada, con histéresis para que el ruido no lo dispare.
// La sensibilidad es «cuánto baja la señal» para contar como tocada (% del basal). Se cambia en el portal
// (192.168.4.1, barra «sensibilidad del toque») o con + / - en el Monitor Serie, y queda guardada.
#define CAIDA_DEF       30        // tocada = señal < basal × (1 − 30 %) durante 5 lecturas seguidas (250 ms)
#define CAIDA_MIN       10
#define CAIDA_MAX       70
#define SUELTA_MARGEN   0.10f     // no tocada = señal > basal × (1 − caída + 10 %) durante 5 lecturas
#define TOUCH_ON_N      5
#define TOUCH_OFF_N     5
#define TOUCH_STUCK_MS  8000
#define CALIB_MS        2500      // ~50 valores de la señal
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
int caidaPct = CAIDA_DEF;
float touchRatio = 1.0f - CAIDA_DEF / 100.0f;
unsigned long calibUntil = 0, lastTouchMs = 0;
uint32_t touchesN = 0;
bool toquePendiente = false;
// La hoja marca 0 (o casi) aun calibrada: cable a GND, pin equivocado o el core. No se recalibra sola
// en bucle: se avisa, y «recalibrar» (o «b») lo intenta otra vez.
bool hojaCero = false, hojaCalibrada = false;
#define HOJA_MIN  20        // en la escala nueva: menos de 20 es un cable a GND o el core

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
  caidaPct = constrain(prefs.getInt("caida", CAIDA_DEF), CAIDA_MIN, CAIDA_MAX);
  touchRatio = 1.0f - caidaPct / 100.0f;
  prefs.end();
}

void guardarConfig() {
  prefs.begin("taller", false);
  prefs.putString("slug", cfgSlug);
  prefs.putString("token", cfgToken);
  prefs.putInt("seco", soilDry);
  prefs.putInt("mojado", soilWet);
  prefs.putInt("caida", caidaPct);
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
<p style="margin:12px 0 4px">sensibilidad del toque · <b id="sv">…</b></p>
<input type="range" id="sen" min="10" max="70" step="5" style="width:100%;padding:0;accent-color:#A8C800">
<p style="opacity:.6;font-size:11px;margin-top:2px">← más sensible · menos sensible →<br>tocada cuando la señal baja ese % de su basal. Si marca tocada sola, muévela a la derecha. Se guarda en la placa.</p>
<p style="opacity:.6;font-size:11px">toca la hoja, sopla al DHT22: los números deben moverse.</p></div>
<form action="/pasos" method="get"><button>conectar a tu red →</button></form>
<script>(function(){function $(i){return document.getElementById(i)}function f(){fetch('/vivo').then(function(r){return r.json()}).then(function(d){
$('vs').textContent=(d.suelo<50||d.suelo>4050)?'sin señal: revisa AOUT en 34 y VCC en 3V3':d.pct+' % (lectura '+d.suelo+')';
$('va').textContent=d.temp===null?'sin lectura: revisa OUT en 25 y + en 3V3':d.temp+' °C · '+d.hum+' %';
$('hp').firstChild.textContent='hoja · pin '+d.pin;
if(d.cal){$('vh').textContent='calibrando: no toques la hoja';$('vh').style.color='#E6E7E8';$('hb').textContent='aprendiendo su basal…'}
else if(d.cero){$('vh').textContent='la hoja marca 0: revisa el core o el cable del pin '+d.pin;$('vh').style.color='#C23B22';$('hb').textContent='aprieta «recalibrar hoja» para intentar otra vez'}
else if(d.hoja<20){$('vh').textContent='sin señal: revisa el cable del pin '+d.pin+' (¿toca GND?)';$('vh').style.color='#C23B22';$('hb').textContent=''}
else{$('vh').textContent='señal '+d.hoja+' · '+(d.toca?'TOCADA':'no tocada');$('vh').style.color=d.toca?'#A8C800':'';$('hb').textContent='basal '+d.base+' · tocada bajo '+d.umbral+' · toques '+d.toques}
}).catch(function(){})}
$('cal').onclick=function(){fetch('/calibrar').then(f)};
$('sen').oninput=function(){$('sv').textContent='baja '+this.value+' %'};
$('sen').onchange=function(){fetch('/sensibilidad?caida='+this.value).then(f)};
fetch('/sensibilidad').then(function(r){return r.json()}).then(function(d){$('sen').value=d.caida;$('sv').textContent='baja '+d.caida+' %'});
f();setInterval(f,1000)})()</script>)BM";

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
  for (int i = 0; i < 6; i++) { leerHoja(); delay(10); }   // ~6 × 43 ms
  char b[280];
  snprintf(b, sizeof(b),
           "{\"suelo\":%d,\"pct\":%.0f,\"temp\":%s,\"hum\":%s,\"pin\":%d,\"hoja\":%.0f,"
           "\"cal\":%s,\"cero\":%s,\"base\":%.0f,\"umbral\":%.0f,\"toca\":%s,\"toques\":%lu,\"caida\":%d}",
           s, soilNorm(s), tt, hh, PIN_LEAF, hoja.raw,
           calibUntil ? "true" : "false", hojaCero ? "true" : "false", hoja.base, hoja.base * touchRatio,
           hoja.touched ? "true" : "false", (unsigned long)touchesN, caidaPct);
  wm.server->sendHeader("Cache-Control", "no-store");
  wm.server->send(200, "application/json", b);
}

// ---------- Conectar la placa, paso a paso (/pasos) ----------
// Reemplaza la página «Configure WiFi» de WiFiManager (todo junto y en inglés) por una pregunta por
// pantalla, como el onboarding y el montaje de la web. Sin JS externo: funciona en el portal cautivo
// de iOS y Android. Al final manda todo a /wifisave de WiFiManager (s, p, slug, token, seco, mojado),
// así que guardar y conectarse siguen igual que antes.
const char PORTAL_PASOS[] PROGMEM = R"BM(<style>.bar{height:3px;background:#333;margin:6px 0 26px}.bar i{display:block;height:3px;background:var(--lima);transition:width .3s}
.paso{display:none}.paso.on{display:block}.q2{font-size:17px;line-height:1.45;margin:0 0 6px}.ay{opacity:.6;font-size:11px;line-height:1.6;margin:8px 0 0}
.red{display:flex;justify-content:space-between;width:100%;box-sizing:border-box;text-align:left;background:transparent!important;color:var(--tx)!important;border:1px solid #555!important;padding:14px 16px!important;margin:8px 0 0!important;letter-spacing:.06em!important;text-transform:none!important;font-size:14px!important}
.red.sel{border-color:var(--lima)!important;color:var(--lima)!important}.nav{display:flex;gap:10px}.nav button{margin-top:22px}.err{color:var(--err);font-size:12px;min-height:16px;margin:8px 0 0}
dl{font-size:13px;line-height:1.5}dt{opacity:.6;font-size:11px;text-transform:uppercase;letter-spacing:.2em;margin-top:12px}dd{margin:2px 0 0}details{margin-top:20px;font-size:13px}summary{cursor:pointer;opacity:.8}</style>
<div class="wrap"><h1>Tu planta</h1><h3 class="et" id="pn">paso 1 de 5</h3><div class="bar"><i id="pb" style="width:20%"></i></div>
<div class="paso on" id="p1"><p class="q2">Elige la red WiFi de tu casa o tu hotspot</p>
<div id="redes"><p class="ay">buscando redes…</p></div><button type="button" class="D" id="busca">buscar de nuevo</button>
<label>o escribe su nombre</label><input id="ssid" autocomplete="off" autocapitalize="off" placeholder="nombre de la red">
<p class="ay">Solo redes de 2,4 GHz. Si usarás el hotspot de este mismo celular, escribe su nombre (iPhone: Ajustes › Compartir internet, con «Maximizar compatibilidad» activado). Lo enciendes al final.</p></div>
<div class="paso" id="p2"><p class="q2">Clave del WiFi <b id="n2"></b></p><input id="clave" type="password" autocomplete="off" autocapitalize="off" placeholder="clave de la red">
<label style="text-transform:none;letter-spacing:.04em"><input type="checkbox" id="ver"> ver la clave</label><p class="ay">Si la red no tiene clave, déjalo vacío.</p></div>
<div class="paso" id="p3"><p class="q2">Código de tu planta</p><input id="slug" autocomplete="off" autocapitalize="off" placeholder="fv-k7f3" maxlength="7">
<p class="ay">Te lo dio la web al sembrar tu planta: empieza con «fv-».</p></div>
<div class="paso" id="p4"><p class="q2">Clave de la placa</p><input id="token" autocomplete="off" autocapitalize="off" placeholder="8 letras y números" maxlength="8">
<p class="ay">También te la dio la web al sembrar, junto al código.</p></div>
<div class="paso" id="p5"><p class="q2">Revisa y conecta</p><dl><dt>red</dt><dd id="r1"></dd><dt>código de planta</dt><dd id="r3"></dd><dt>clave de la placa</dt><dd id="r4"></dd></dl>
<details><summary>calibrar el sensor de suelo (opcional)</summary><p class="ay">Lectura ahora: <b id="sl">…</b>. Saca el sensor al aire y anota la lectura en «seco»; mételo en un vaso de agua (sin mojar la parte de arriba) y anótala en «mojado».</p>
<label>suelo seco (al aire)</label><input id="seco" inputmode="numeric" value="%SECO%"><label>suelo mojado (en agua)</label><input id="mojado" inputmode="numeric" value="%MOJADO%"></details></div>
<div class="paso" id="p6"><p class="q2">Listo: tu placa se está conectando a <b id="n6"></b></p>
<p class="ay" style="font-size:13px;opacity:.85">Si es el hotspot de este celular, actívalo ahora y aprieta EN en la placa. Esta red (biomechanics-…) se apaga sola: vuelve a tu WiFi normal y busca tu planta en el jardín. Si algo falla, mantén BOOT 3 s para volver aquí.</p></div>
<p class="err" id="er"></p><div class="nav" id="nav"><button type="button" class="D" id="at">atrás</button><button type="button" id="sg">siguiente</button></div>
<p class="ay" style="text-align:center;margin-top:18px"><a href="/">← volver a tu placa en vivo</a></p></div>
<script>(function(){var $=function(i){return document.getElementById(i)},n=1,N=5,red='';
function pinta(){for(var i=1;i<=6;i++)$('p'+i).className='paso'+(i==n?' on':'');$('pn').textContent=n<=N?'paso '+n+' de '+N:'conectando';$('pb').style.width=Math.min(n,N)/N*100+'%';
$('at').style.visibility=n>1?'visible':'hidden';$('sg').textContent=n==N?'guardar y conectar':'siguiente';$('nav').style.display=n>N?'none':'flex';$('er').textContent='';
if(n==2)$('n2').textContent='«'+red+'»';if(n==5){$('r1').textContent=red;$('r3').textContent=$('slug').value;$('r4').textContent=$('token').value;sl()}window.scrollTo(0,0)}
function sl(){fetch('/vivo').then(function(r){return r.json()}).then(function(d){$('sl').textContent=d.suelo})['catch'](function(){})}
function lista(){$('redes').innerHTML='<p class="ay">buscando redes…</p>';fetch('/redes').then(function(r){return r.json()}).then(function(L){var h='';
L.forEach(function(x){h+='<button type="button" class="red" data-s="'+x.s.replace(/"/g,'&quot;')+'"><span></span><span>'+(x.r>-60?'▮▮▮':x.r>-75?'▮▮▯':'▮▯▯')+'</span></button>'});
$('redes').innerHTML=h||'<p class="ay">no encontré redes: escríbela abajo</p>';var b=$('redes').querySelectorAll('.red');for(var i=0;i<b.length;i++){b[i].firstChild.textContent=b[i].getAttribute('data-s');
b[i].onclick=function(){var t=this;for(var j=0;j<b.length;j++)b[j].className='red';t.className='red sel';$('ssid').value=t.getAttribute('data-s')}}})['catch'](function(){$('redes').innerHTML='<p class="ay">no pude buscar: escribe el nombre abajo</p>'})}
function ok(){var v;if(n==1){red=$('ssid').value.trim();if(!red)return 'elige una red o escribe su nombre'}
if(n==3){v=$('slug').value.trim().toLowerCase().replace(/\s/g,'');$('slug').value=v;if(!/^fv-[a-z0-9]{4}$/.test(v))return 'el código es «fv-» y 4 letras o números'}
if(n==4){v=$('token').value.trim().toLowerCase().replace(/\s/g,'');$('token').value=v;if(!/^[a-z0-9]{8}$/.test(v))return 'la clave tiene 8 letras o números'}return ''}
function guarda(){var b='s='+encodeURIComponent(red)+'&p='+encodeURIComponent($('clave').value)+'&slug='+encodeURIComponent($('slug').value)+'&token='+encodeURIComponent($('token').value)+'&seco='+encodeURIComponent($('seco').value)+'&mojado='+encodeURIComponent($('mojado').value);
$('n6').textContent='«'+red+'»';n=6;pinta();fetch('/wifisave',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b})['catch'](function(){})}
$('sg').onclick=function(){var e=ok();if(e){$('er').textContent=e;return}if(n==N)guarda();else{n++;pinta()}};$('at').onclick=function(){if(n>1){n--;pinta()}};
$('ver').onchange=function(){$('clave').type=this.checked?'text':'password'};$('busca').onclick=lista;$('ssid').oninput=function(){var b=$('redes').querySelectorAll('.red');for(var j=0;j<b.length;j++)b[j].className='red'};
$('slug').value='%SLUG%';$('token').value='%TOKEN%';pinta();lista()})()</script>)BM";

void servirPasos() {
  String pag = FPSTR(PORTAL_PASOS);
  pag.replace("%SECO%", String(soilDry));
  pag.replace("%MOJADO%", String(soilWet));
  pag.replace("%SLUG%", cfgSlug);     // solo [a-z0-9-]: ya validados al guardar
  pag.replace("%TOKEN%", cfgToken);
  wm.server->sendHeader("Cache-Control", "no-store");
  wm.server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  wm.server->send(200, "text/html; charset=utf-8", "");
  wm.server->sendContent("<!DOCTYPE html><html lang=\"es\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>Tu planta</title>");
  wm.server->sendContent_P(PORTAL_HEAD);
  wm.server->sendContent("</head><body>");
  wm.server->sendContent(pag);
  wm.server->sendContent("</body></html>");
  wm.server->sendContent("");
}

// Redes que ve la placa, sin repetir, de la más fuerte a la más débil (máx. 15).
void servirRedes() {
  int n = WiFi.scanNetworks();
  String j = "[";
  int puestos = 0;
  for (int k = 0; k < n && puestos < 15; k++) {
    int mejor = -1;                       // la más fuerte que todavía no está
    for (int i = 0; i < n; i++) {
      String si = WiFi.SSID(i);
      if (!si.length() || j.indexOf("\"s\":\"" + si + "\"") >= 0) continue;
      if (mejor < 0 || WiFi.RSSI(i) > WiFi.RSSI(mejor)) mejor = i;
    }
    if (mejor < 0) break;
    String si = WiFi.SSID(mejor);
    String esc;
    for (char c : si) { if (c == '"' || c == '\\') esc += '\\'; if ((uint8_t)c >= 32) esc += c; }
    if (puestos++) j += ",";
    j += "{\"s\":\"" + esc + "\",\"r\":" + String(WiFi.RSSI(mejor)) + "}";
  }
  j += "]";
  WiFi.scanDelete();
  wm.server->sendHeader("Cache-Control", "no-store");
  wm.server->send(200, "application/json", j);
}

void fijarCaida(int pct) {
  caidaPct = constrain(pct, CAIDA_MIN, CAIDA_MAX);
  touchRatio = 1.0f - caidaPct / 100.0f;
  prefs.begin("taller", false); prefs.putInt("caida", caidaPct); prefs.end();
  hoja.touched = false; hoja.onCnt = 0; hoja.offCnt = 0;
  Serial.printf("[tacto] sensibilidad: tocada cuando la señal baja %d %% del basal (umbral %.0f)\n", caidaPct, hoja.base * touchRatio);
}

void servirSensibilidad() {
  if (wm.server->hasArg("caida")) fijarCaida(wm.server->arg("caida").toInt());
  char b[32]; snprintf(b, sizeof(b), "{\"caida\":%d}", caidaPct);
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
  wm.server->on("/sensibilidad", servirSensibilidad);
  wm.server->on("/pasos", servirPasos);
  wm.server->on("/redes", servirRedes);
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
  // «Configure WiFi» de WiFiManager se reemplaza por /pasos (botón «conectar a tu red» en PORTAL_VIVO)
  std::vector<const char *> menu = {"custom", "exit"};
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
  uint32_t r = 0;
  for (int i = 0; i < TOUCH_MUESTRAS; i++) r += touchRead(PIN_LEAF);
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

  bool below = hoja.raw < hoja.base * touchRatio;                  // bajo el umbral de toque
  bool above = hoja.raw > hoja.base * min(0.97f, touchRatio + SUELTA_MARGEN);  // sobre el de soltar
  if (below) { hoja.offCnt = 0; if (hoja.onCnt < 255) hoja.onCnt++; } else hoja.onCnt = 0;
  if (above) { if (hoja.offCnt < 255) hoja.offCnt++; } else hoja.offCnt = 0;

  if (!hoja.touched && hoja.onCnt >= TOUCH_ON_N) {
    hoja.touched = true; hoja.since = millis();
    touchesN++; lastTouchMs = millis();
    toquePendiente = true;
    Serial.printf("[hoja] TOCADA  señal %.0f / base %.0f\n", hoja.raw, hoja.base);
  }
  if (hoja.touched && hoja.offCnt >= TOUCH_OFF_N) { hoja.touched = false; Serial.println("[hoja] no tocada"); }
  if (hoja.touched && millis() - hoja.since > TOUCH_STUCK_MS) {
    Serial.printf("[hoja] %d s \"tocando\": corrijo la base %.0f -> %.0f\n", TOUCH_STUCK_MS / 1000, hoja.base, hoja.raw);
    hoja.base = hoja.raw; hoja.touched = false; hoja.onCnt = 0;
  }
  if (!hoja.touched && above) {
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

  char body[460];
  snprintf(body, sizeof(body),
           "{\"p_slug\":\"%s\",\"p_token\":\"%s\",\"p_datos\":{"
           "\"suelo\":%.1f,\"suelo_raw\":%d,\"temp\":%s,\"hum_aire\":%s,"
           "\"senal\":%.0f,\"tocada\":%s,\"hoja1\":%.3f,\"cond\":%.2f,\"toques\":%lu,\"toque\":%s,"
           "\"fase\":\"%s\",\"arco\":%.3f,\"rssi\":%d,\"fw\":\"%s\"}}",
           cfgSlug, cfgToken, soilPct, soilRaw, temp, hum,
           hoja.raw, hoja.touched ? "true" : "false",
           // hoja1 sigue al toque (1 tocada, < 0,5 suelta): la web dice «tocada» cuando hoja1 ≥ 0,5
           hoja.touched ? 1.0f : min(leafLevel(), 0.45f),
           condRel, (unsigned long)touchesN, toque ? "true" : "false",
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
  else Serial.printf("hoja   señal %.0f (entre %.0f y %.0f)  base %.0f  nivel %.2f  %s  toques %lu\n",
                     hoja.raw, hoja.rawMin, hoja.rawMax, hoja.base, leafLevel(),
                     hoja.touched ? "TOCADA" : "no tocada", (unsigned long)touchesN);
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
      fijarCaida(caidaPct + (c == '+' ? -5 : 5));   // + más sensible (baja menos), - menos sensible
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
  // la hoja: más ciclos de medición = más resolución (ver TOUCH_MEASURE). En el core 2.0.17.
  touchSetCycles(TOUCH_MEASURE, TOUCH_SLEEP);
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

  if (now - tTouch >= HOJA_MS) {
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
