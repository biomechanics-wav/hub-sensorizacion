#!/usr/bin/env python3
"""
Biomechanics × LUSH · RAÍCES DE LUZ · app del booth

Escucha el set por la entrada aux del PC, lee el Launchpad X y manda todo a
las plantas a través del ESP32 puente (USB). Abre un panel en el navegador
para elegir qué efectos y sensores están activos.

  python3 raices_booth.py --lista              ver puertos, audio y MIDI
  python3 raices_booth.py                      todo automático
  python3 raices_booth.py --audio 2 --puerto /dev/cu.usbserial-110
  python3 raices_booth.py --sin-audio --sin-launchpad   solo panel

Panel: http://127.0.0.1:8765
"""
import argparse, json, math, queue, sys, threading, time, webbrowser
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import numpy as np

# ---------------------------------------------------------------- estado
ESCENAS = ["folk", "soul", "funk", "disco"]
NOTAS = ["Do", "Do#", "Re", "Mi♭", "Mi", "Fa", "Fa#", "Sol", "La♭", "La", "Si♭", "Si"]
FADERS = ["brillo", "tinte", "musica", "energia", "suave"]
SWITCHES = ["tacto", "cond", "temp", "tono", "beat", "ener", "resp", "rocio", "halo"]

lock = threading.RLock()
st = {
    "esc": 0,
    "brillo": 80, "tinte": 50, "musica": 60, "energia": 45, "suave": 55,   # faders 0-100
    "sw": {k: True for k in SWITCHES},
    "tono": None, "modo": None,           # tonalidad detectada
    "bpm": 0.0, "nivel": 0.0,             # audio
    "olaSeq": 1, "olaOrigen": 1, "olaMs": 8000, "olaT0": 0.0,
    "palEnviada": None, "palCambio": 0.0,
    "ultimoToque": (0, 0.0),              # (planta, hora)
    "plantas": {1: {}, 2: {}, 3: {}},
    "puente": "sin conectar", "launchpad": "sin conectar", "audio": "sin conectar",
    "calma": None,
}


def off_deg():
    """giro de la paleta: tonalidad (±60°, pesa según 'música') + tinte (±180°)"""
    tono = 0.0
    if st["sw"]["tono"] and st["tono"] is not None:
        mayor = st["tono"] if st["modo"] == "mayor" else (st["tono"] + 3) % 12   # menor → su relativa mayor
        quintas = (mayor * 7) % 12                                               # orden de quintas
        tono = ((quintas * 30 + 180) % 360 - 180) / 3.0
    return int(round(tono * st["musica"] / 100.0 + (st["tinte"] - 50) * 3.6))


def pedir_ola():
    """si la paleta cambió, lanza una ola desde una planta (una a la vez)"""
    ahora = time.time()
    pal = (st["esc"], round(off_deg() / 5) * 5)
    if st["palEnviada"] is None:
        st["palEnviada"] = pal
        return
    if pal == st["palEnviada"]:
        return
    if ahora - st["palCambio"] < 0.8:                  # espera a que el fader se quede quieto
        return
    if ahora - st["olaT0"] < st["olaMs"] / 1000.0:     # la ola anterior todavía recorre el camino
        return
    planta, cuando = st["ultimoToque"]
    st["olaOrigen"] = planta if planta and ahora - cuando < 30 else st["olaOrigen"] % 3 + 1
    st["olaMs"] = int(5000 + st["suave"] * 200)
    st["olaSeq"] = (st["olaSeq"] + 1) % 65536
    st["olaT0"] = ahora
    st["palEnviada"] = pal
    log(f"ola de color desde la planta {st['olaOrigen']} · {ESCENAS[pal[0]]} · giro {pal[1]}°")


def tocar_fader(nombre, valor):
    with lock:
        st[nombre] = int(max(0, min(100, valor)))
        st["palCambio"] = time.time()


def log(t):
    print(time.strftime("%H:%M:%S"), t, flush=True)


# ---------------------------------------------------------------- puente (serie)
class Puente:
    def __init__(self, puerto):
        import serial, serial.tools.list_ports
        if not puerto:
            for p in serial.tools.list_ports.comports():
                d = (p.device + " " + (p.description or "")).lower()
                if any(k in d for k in ("usbserial", "wchusb", "ch340", "cp210", "ttyusb", "slab")):
                    puerto = p.device
                    break
        if not puerto:
            raise RuntimeError("no encuentro el ESP32 puente: usa --puerto (ver --lista)")
        self.ser = serial.Serial(puerto, 115200, timeout=0.2)
        time.sleep(1.5)                                      # el ESP32 se reinicia al abrir el puerto
        self.ser.write(b"?\n")
        st["puente"] = puerto
        threading.Thread(target=self.leer, daemon=True).start()

    def enviar(self, linea):
        try:
            self.ser.write((linea + "\n").encode())
        except Exception as e:
            st["puente"] = f"error: {e}"

    def leer(self):
        while True:
            try:
                l = self.ser.readline().decode(errors="ignore").strip()
            except Exception as e:
                st["puente"] = f"error: {e}"
                time.sleep(1)
                continue
            if not l:
                continue
            p = l.split()
            with lock:
                if p[0] == "R" and len(p) >= 3:
                    st["ultimoToque"] = (int(p[1]), time.time())
                    log(f"tocaron la planta {p[1]} (hoja {p[2]})")
                elif p[0] == "P" and len(p) >= 8:
                    k = int(p[1])
                    st["plantas"][k] = {"cond": (int(p[2]) + int(p[3])) / 200.0, "tocadas": int(p[4]),
                                        "toques": int(p[5]), "temp": int(p[6]) / 10 if int(p[6]) > -999 else None,
                                        "hum": int(p[7]), "visto": time.time()}
                elif p[0] == "#":
                    log("puente: " + l[2:])


# ---------------------------------------------------------------- audio (entrada aux)
PERFIL_MAYOR = np.array([6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88])
PERFIL_MENOR = np.array([6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17])


class Audio:
    SR, N, HOP = 22050, 4096, 1024

    def __init__(self, dispositivo, latido_cb):
        import sounddevice as sd
        self.q = queue.Queue(maxsize=64)
        self.buf = np.zeros(self.N)
        self.win = np.hanning(self.N)
        f = np.fft.rfftfreq(self.N, 1 / self.SR)
        ok = (f > 55) & (f < 2000)
        self.pc_bin = np.full(len(f), -1)
        self.pc_bin[ok] = (np.round(12 * np.log2(f[ok] / 440.0)).astype(int) + 9) % 12
        self.bajo = (f > 30) & (f < 180)
        self.chroma = np.zeros(12)
        self.prev = None
        self.flux = deque(maxlen=int(1.5 * self.SR / self.HOP))
        self.golpes = deque(maxlen=16)
        self.pico = 1e-4
        self.candidato, self.votos = None, 0
        self.t_eval = 0
        self.latido_cb = latido_cb
        self.stream = sd.InputStream(device=dispositivo, channels=1, samplerate=self.SR,
                                     blocksize=self.HOP, callback=self.cb)
        self.stream.start()
        st["audio"] = str(sd.query_devices(dispositivo, "input")["name"])
        threading.Thread(target=self.analizar, daemon=True).start()

    def cb(self, data, frames, t, status):
        try:
            self.q.put_nowait(data[:, 0].copy())
        except queue.Full:
            pass

    def analizar(self):
        while True:
            x = self.q.get()
            self.buf = np.concatenate([self.buf[len(x):], x])
            ahora = time.time()
            # energía: RMS contra un pico que baja lento
            rms = float(np.sqrt(np.mean(x * x)))
            self.pico = max(rms, self.pico * 0.9995)
            nivel = min(1.0, rms / (self.pico + 1e-6))
            mag = np.abs(np.fft.rfft(self.buf * self.win))
            # golpes: flujo espectral en los bajos
            b = mag[self.bajo]
            fl = 0.0 if self.prev is None else float(np.sum(np.maximum(0, b - self.prev)))
            self.prev = b
            hay_golpe = False
            if len(self.flux) > 10:
                m, s = np.mean(self.flux), np.std(self.flux)
                ultimo = self.golpes[-1] if self.golpes else 0
                if fl > m + 1.5 * s and ahora - ultimo > 0.3 and rms > 0.003:
                    hay_golpe = True
                    self.golpes.append(ahora)
            self.flux.append(fl)
            # cromagrama que se olvida en ~15 s
            c = np.bincount(self.pc_bin[self.pc_bin >= 0], weights=mag[self.pc_bin >= 0], minlength=12)
            self.chroma = self.chroma * 0.997 + c / (np.sum(c) + 1e-9)
            with lock:
                st["nivel"] = st["nivel"] * 0.85 + nivel * 0.15
                if len(self.golpes) >= 6:
                    iv = np.diff(np.array(self.golpes))
                    iv = iv[(iv > 0.25) & (iv < 1.5)]
                    if len(iv) >= 4:
                        bpm = 60.0 / float(np.median(iv))
                        while bpm < 80: bpm *= 2
                        while bpm > 160: bpm /= 2
                        st["bpm"] = st["bpm"] * 0.8 + bpm * 0.2 if st["bpm"] else bpm
            if hay_golpe:
                self.latido_cb(min(255, int(120 + 135 * nivel)))
            if ahora - self.t_eval > 2 and rms > 0.003:
                self.t_eval = ahora
                self.evaluar_tono()

    def evaluar_tono(self):
        ch = self.chroma - np.mean(self.chroma)
        mejor, cual = -9, None
        for t in range(12):
            for modo, perfil in (("mayor", PERFIL_MAYOR), ("menor", PERFIL_MENOR)):
                r = float(np.corrcoef(ch, np.roll(perfil, t))[0, 1])
                if r > mejor:
                    mejor, cual = r, (t, modo)
        if cual == self.candidato:
            self.votos += 1
        else:
            self.candidato, self.votos = cual, 1
        with lock:
            if self.votos >= 3 and cual != (st["tono"], st["modo"]):     # ~6 s estable
                st["tono"], st["modo"] = cual
                log(f"tonalidad: {NOTAS[cual[0]]} {cual[1]}")


# ---------------------------------------------------------------- Launchpad X
# Modo Programmer: pad = 10 × fila + columna (fila 1 abajo). Colores = índice de la paleta.
COL_FADER = [13, 53, 37, 9, 21]                     # amarillo, magenta, cian, naranja, verde
COL7 = {8: ("esc", 0, 9), 7: ("esc", 1, 5), 6: ("esc", 2, 49), 5: ("esc", 3, 57),
        4: ("dest", 1, 21), 3: ("dest", 2, 37), 2: ("dest", 3, 45), 1: ("calma", 0, 1)}


class Launchpad:
    def __init__(self, puente):
        import mido
        self.mido, self.puente = mido, puente
        nombre = lambda ns: next((n for n in ns if ("LPX" in n or "Launchpad X" in n) and "DAW" not in n), None)
        ent, sal = nombre(mido.get_input_names()), nombre(mido.get_output_names())
        if not ent or not sal:
            raise RuntimeError("no encuentro el Launchpad X (¿USB-C conectado?)")
        self.out = mido.open_output(sal)
        self.out.send(mido.Message("sysex", data=[0x00, 0x20, 0x29, 0x02, 0x0C, 0x0E, 0x01]))   # modo Programmer
        self.inp = mido.open_input(ent, callback=self.recibir)
        st["launchpad"] = ent
        self.dibujado = {}
        self.pintar()

    def luz(self, nota, color, canal=0):
        if self.dibujado.get(nota) != (color, canal):
            self.dibujado[nota] = (color, canal)
            self.out.send(self.mido.Message("note_on", channel=canal, note=nota, velocity=color))

    def pintar(self):
        with lock:
            for c, f in enumerate(FADERS):
                alto = round(st[f] / 100 * 7) + 1
                for fila in range(1, 9):
                    self.luz(fila * 10 + c + 1, COL_FADER[c] if fila <= alto else 0)
            for fila, (tipo, v, color) in COL7.items():
                activo = tipo == "esc" and st["esc"] == v
                self.luz(fila * 10 + 7, color, 2 if activo else 0)     # canal 3 = la escena activa late
            for fila in range(1, 9):
                self.luz(fila * 10 + 6, 0); self.luz(fila * 10 + 8, 0)

    def recibir(self, m):
        if m.type != "note_on" or m.velocity == 0:
            return
        fila, col = divmod(m.note, 10)
        if 1 <= col <= 5 and 1 <= fila <= 8:
            tocar_fader(FADERS[col - 1], (fila - 1) / 7 * 100)
        elif col == 7 and fila in COL7:
            tipo, v, _ = COL7[fila]
            if tipo == "esc":
                with lock:
                    st["esc"] = v; st["palCambio"] = time.time() - 1     # cambia sin esperar
                log(f"escena {ESCENAS[v]}")
            elif tipo == "dest":
                self.puente and self.puente.enviar(f"D {v}")
                with lock: st["ultimoToque"] = (v, time.time())
            elif tipo == "calma":
                with lock: st["calma"] = (time.time(), st["energia"])
                log("calma: la energía baja en 10 s")
        self.pintar()


# ---------------------------------------------------------------- panel web
PANEL = r"""<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>Raíces · booth</title>
<style>body{background:#0c0f0e;color:#e6e7e8;font:16px/1.5 system-ui;margin:0;padding:16px;max-width:900px}
h1{font-size:28px;margin:0 0 4px}h2{font-size:17px;margin:20px 0 8px;color:#a8c800}
.g{display:grid;grid-template-columns:repeat(auto-fit,minmax(200px,1fr));gap:8px}
label,.c{border:1px solid #333;border-radius:10px;padding:10px;display:flex;gap:8px;align-items:center}
input[type=range]{width:100%;accent-color:#a8c800}input[type=checkbox]{width:20px;height:20px;accent-color:#a8c800}
button{background:none;color:#e6e7e8;border:1px solid #555;border-radius:20px;padding:10px 14px;font:inherit;cursor:pointer}
button.on{background:#a8c800;color:#000}.m{font-family:ui-monospace,monospace;font-size:13px;color:#9aa6a0}</style>
<h1>Raíces de luz · booth</h1><div class=m id=info></div>
<h2>Escena</h2><div id=esc></div>
<h2>Faders (también en el Launchpad)</h2><div class=g id=fad></div>
<h2>Efectos y sensores activos</h2><div class=g id=sw></div>
<h2>Destello a mano</h2><button onclick="set({destello:1})">Planta 1</button> <button onclick="set({destello:2})">Planta 2</button> <button onclick="set({destello:3})">Planta 3</button>
<h2>Plantas</h2><div class=g id=pl></div>
<script>
const SWN={tacto:'Tacto de las hojas',cond:'Conductividad',temp:'Temperatura del aire',tono:'Tonalidad del track',beat:'Latido (BPM)',ener:'Energía de la música',resp:'Respiración',rocio:'Rocío',halo:'Halo de llegada'};
const FN={brillo:'Brillo',tinte:'Tinte',musica:'Música ↔ sensores',energia:'Energía',suave:'Suavidad'};
let tocando=0;
function set(o){fetch('/set',{method:'POST',body:JSON.stringify(o)}).then(pintar)}
function pintar(){fetch('/estado').then(r=>r.json()).then(s=>{
 info.textContent=`puente ${s.puente} · launchpad ${s.launchpad} · audio ${s.audio} · tonalidad ${s.tonoTxt} · ${s.bpm.toFixed(0)} BPM · nivel ${(s.nivel*100).toFixed(0)}%`;
 esc.innerHTML=['folk','soul','funk','disco'].map((n,i)=>`<button class="${s.esc==i?'on':''}" onclick="set({esc:${i}})">${n}</button>`).join(' ');
 if(!tocando)fad.innerHTML=Object.keys(FN).map(k=>`<label>${FN[k]}<input type=range value=${s[k]} onpointerdown="tocando=1" onpointerup="tocando=0" oninput="set({${k}:+this.value})"></label>`).join('');
 sw.innerHTML=Object.keys(SWN).map(k=>`<label><input type=checkbox ${s.sw[k]?'checked':''} onchange="set({sw:{${k}:this.checked}})">${SWN[k]}</label>`).join('');
 pl.innerHTML=[1,2,3].map(k=>{const p=s.plantas[k]||{};const vivo=p.visto&&Date.now()/1000-p.visto<5;
  return `<div class=c>Planta ${k} · ${vivo?'OK':'sin señal'}<br>${vivo?`cond ${p.cond.toFixed(2)} · toques ${p.toques}${p.temp!=null?` · ${p.temp} °C ${p.hum}%`:''}`:''}</div>`}).join('');
})}
pintar();setInterval(pintar,1000);
</script>"""


class Panel(BaseHTTPRequestHandler):
    puente = None
    launchpad = None

    def log_message(self, *a):
        pass

    def do_GET(self):
        if self.path.startswith("/estado"):
            with lock:
                s = {k: v for k, v in st.items() if k not in ("palEnviada", "ultimoToque", "calma")}
                s["tonoTxt"] = f"{NOTAS[st['tono']]} {st['modo']}" if st["tono"] is not None else "—"
            body = json.dumps(s).encode()
            ctype = "application/json"
        else:
            body, ctype = PANEL.encode(), "text/html; charset=utf-8"
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        o = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        with lock:
            for k, v in o.items():
                if k in FADERS:
                    tocar_fader(k, v)
                elif k == "esc" and 0 <= int(v) < 4:
                    st["esc"] = int(v); st["palCambio"] = time.time() - 1
                elif k == "sw":
                    for s2, on in v.items():
                        if s2 in st["sw"]:
                            st["sw"][s2] = bool(on)
                elif k == "destello" and Panel.puente:
                    Panel.puente.enviar(f"D {int(v)}")
                    st["ultimoToque"] = (int(v), time.time())
        if Panel.launchpad:
            Panel.launchpad.pintar()
        self.send_response(204)
        self.end_headers()


# ---------------------------------------------------------------- principal
def linea_estado():
    with lock:
        if st["calma"]:
            t0, e0 = st["calma"]
            k = min(1.0, (time.time() - t0) / 10)
            st["energia"] = int(e0 + (10 - e0) * k)
            if k >= 1:
                st["calma"] = None
        pedir_ola()
        esc, off = st["palEnviada"] or (st["esc"], off_deg())
        m = st["musica"] / 100.0
        audio_e = st["nivel"] if (st["sw"]["ener"] and st["audio"] != "sin conectar") else 1.0
        energia = st["energia"] / 100.0 * (1 - m + m * min(1.0, 0.3 + audio_e))
        sw = sum(1 << i for i, k in enumerate(SWITCHES) if st["sw"][k])
        bpm10 = int(st["bpm"] * 10) if st["sw"]["beat"] else 0
        return (f"S {esc} {off} {int(m * 255)} {st['olaSeq']} {st['olaOrigen']} {st['olaMs']} "
                f"{int(st['brillo'] * 2.55)} {int(energia * 255)} {int(st['suave'] * 2.55)} {sw} {bpm10}")


def listar():
    try:
        import serial.tools.list_ports
        print("Puertos serie:")
        for p in serial.tools.list_ports.comports():
            print("  ", p.device, "·", p.description)
    except ImportError:
        print("  (falta pyserial)")
    try:
        import sounddevice as sd
        print("Entradas de audio (usa el número con --audio):")
        for i, d in enumerate(sd.query_devices()):
            if d["max_input_channels"] > 0:
                print(f"   {i}: {d['name']}")
    except ImportError:
        print("  (falta sounddevice)")
    try:
        import mido
        print("MIDI:", mido.get_input_names())
    except ImportError:
        print("  (falta mido / python-rtmidi)")


def main():
    ap = argparse.ArgumentParser(description="Raíces de luz · app del booth")
    ap.add_argument("--lista", action="store_true")
    ap.add_argument("--puerto")
    ap.add_argument("--audio", type=int, default=None, help="número de la entrada de audio (ver --lista)")
    ap.add_argument("--sin-audio", action="store_true")
    ap.add_argument("--sin-launchpad", action="store_true")
    ap.add_argument("--sin-navegador", action="store_true")
    a = ap.parse_args()
    if a.lista:
        listar(); return

    puente = None
    try:
        puente = Puente(a.puerto)
        log(f"puente en {st['puente']}")
    except Exception as e:
        log(f"PUENTE: {e}")
    Panel.puente = puente

    def latido(fuerza):
        if puente and st["sw"]["beat"]:
            puente.enviar(f"L {fuerza}")

    if not a.sin_audio:
        try:
            Audio(a.audio, latido)
            log(f"audio: {st['audio']}")
        except Exception as e:
            log(f"AUDIO: {e}")
    if not a.sin_launchpad:
        try:
            Panel.launchpad = Launchpad(puente)
            log(f"launchpad: {st['launchpad']}")
        except Exception as e:
            log(f"LAUNCHPAD: {e}")

    srv = ThreadingHTTPServer(("127.0.0.1", 8765), Panel)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    log("panel en http://127.0.0.1:8765")
    if not a.sin_navegador:
        webbrowser.open("http://127.0.0.1:8765")

    try:
        while True:
            l = linea_estado()
            if puente:
                puente.enviar(l)
            if Panel.launchpad and st["calma"]:
                Panel.launchpad.pintar()
            time.sleep(0.2)
    except KeyboardInterrupt:
        print()


if __name__ == "__main__":
    main()
