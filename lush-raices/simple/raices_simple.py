#!/usr/bin/env python3
"""
Biomechanics × LUSH · RAÍCES DE LUZ · SIMPLE

Launchpad X → este script → ESP32 por USB → (radio) → las tiras del techo.
Solo color: sin plantas, sin sensores, sin audio, sin panel.

  python3 raices_simple.py              busca solo el Launchpad y el ESP32
  python3 raices_simple.py --lista      muestra puertos serie y MIDI
  python3 raices_simple.py --puerto /dev/cu.usbserial-110

LAUNCHPAD (de arriba hacia abajo)
  filas 8 a 4   40 colores: tócalo y las tiras cambian suave a ese color
  fila 3        efectos: fijo · respira · ola · arcoíris · chispas · latido · cometa · apagar
  fila 2        velocidad (1 a 8)
  fila 1        brillo (1 a 8)
Ctrl+C para salir.
"""
import argparse, colorsys, sys, threading, time

import mido
import serial, serial.tools.list_ports

EFECTOS = ["fijo", "respira", "ola", "arcoíris", "chispas", "latido", "cometa", "apagar"]
EF_RGB = [(127, 127, 127), (40, 90, 127), (0, 110, 127), (127, 50, 110),
          (127, 120, 60), (127, 20, 30), (90, 60, 127), (30, 0, 0)]
BRILLO = [10, 25, 45, 70, 100, 140, 190, 255]
SYSEX = [0x00, 0x20, 0x29, 0x02, 0x0C]

# colores: (tono, saturación) en la escala de FastLED (0-255)
COLORES = {}
for col in range(8):
    COLORES[80 + col + 1] = (col * 32, 255)          # fila 8: vivos
    COLORES[70 + col + 1] = (col * 32 + 16, 255)     # fila 7: vivos intermedios
    COLORES[60 + col + 1] = (col * 32, 150)          # fila 6: suaves
    COLORES[50 + col + 1] = (col * 32 + 16, 150)     # fila 5: suaves intermedios
for col, hs in enumerate([(0, 0), (28, 90), (22, 170), (16, 230), (240, 90), (140, 90), (100, 90), (190, 90)]):
    COLORES[40 + col + 1] = hs                       # fila 4: blancos y pasteles

st = {"h": 20, "s": 220, "ef": 1, "vel": 3, "bri": 4}
lock = threading.Lock()


def rgb(h, s, luz=1.0):
    r, g, b = colorsys.hsv_to_rgb((h % 256) / 256, s / 255, 1.0)
    return tuple(int(x * 127 * luz) for x in (r, g, b))


def buscar_puerto():
    for p in serial.tools.list_ports.comports():
        d = (p.device + " " + (p.description or "")).lower()
        if any(k in d for k in ("usbserial", "wchusb", "ch340", "cp210", "ttyusb", "slab")):
            return p.device
    return None


def buscar_launchpad():
    elegir = lambda ns: next((n for n in ns if ("LPX" in n or "Launchpad X" in n) and "DAW" not in n), None)
    return elegir(mido.get_input_names()), elegir(mido.get_output_names())


class App:
    def __init__(self, puerto):
        self.ser = serial.Serial(puerto, 115200, timeout=0.2)
        time.sleep(1.5)                                  # el ESP32 se reinicia al abrir el puerto
        ent, sal = buscar_launchpad()
        if not ent or not sal:
            sys.exit("No encuentro el Launchpad X. ¿Está por USB-C? Cierra Ableton u otro programa que lo use.")
        self.out = mido.open_output(sal)
        self.out.send(mido.Message("sysex", data=SYSEX + [0x0E, 0x01]))     # modo Programmer
        self.inp = mido.open_input(ent, callback=self.tocar)
        print(f"ESP32: {puerto} · Launchpad: {ent}")
        threading.Thread(target=self.leer, daemon=True).start()
        self.enviar()
        self.pintar()

    def enviar(self):
        with lock:
            linea = f"C {st['h']} {st['s']} 255 {st['ef']} {st['vel']} {BRILLO[st['bri']]}\n"
        try:
            self.ser.write(linea.encode())
        except serial.SerialException as e:
            print("! se perdió el ESP32:", e)

    def leer(self):
        while True:
            try:
                l = self.ser.readline().decode(errors="ignore").strip()
            except serial.SerialException:
                time.sleep(1); continue
            if l:
                print("  ESP32 ›", l)

    def pintar(self):
        specs = []
        with lock:
            for pad, (h, s) in COLORES.items():
                elegido = (h, s) == (st["h"], st["s"])
                specs.append((pad, rgb(h, s, 1.0 if elegido else 0.3)))
            for c in range(8):
                r, g, b = EF_RGB[c]
                f = 1.0 if st["ef"] == c else 0.2
                specs.append((31 + c, (int(r * f), int(g * f), int(b * f))))
                specs.append((21 + c, (0, 90, 110) if c < st["vel"] else (0, 8, 10)))
                specs.append((11 + c, (110, 110, 110) if c <= st["bri"] else (8, 8, 8)))
        data = SYSEX + [0x03]
        for pad, (r, g, b) in specs:
            data += [0x03, pad, r, g, b]
        self.out.send(mido.Message("sysex", data=data))

    def tocar(self, m):
        if m.type != "note_on" or m.velocity == 0:
            return
        fila, col = divmod(m.note, 10)
        if not 1 <= col <= 8:
            return
        with lock:
            if m.note in COLORES:
                st["h"], st["s"] = COLORES[m.note]
                print(f"color tono {st['h']} sat {st['s']}")
            elif fila == 3:
                st["ef"] = col - 1; print("efecto", EFECTOS[col - 1])
            elif fila == 2:
                st["vel"] = col; print("velocidad", col)
            elif fila == 1:
                st["bri"] = col - 1; print("brillo", col)
            else:
                return
        self.enviar()
        self.pintar()

    def cerrar(self):
        try:
            self.out.send(mido.Message("sysex", data=SYSEX + [0x0E, 0x00]))   # vuelve al modo normal
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser(description="Raíces de luz · simple")
    ap.add_argument("--lista", action="store_true")
    ap.add_argument("--puerto")
    a = ap.parse_args()
    if a.lista:
        print("Puertos serie:")
        for p in serial.tools.list_ports.comports():
            print("  ", p.device, "·", p.description)
        print("MIDI:", mido.get_input_names())
        return
    puerto = a.puerto or buscar_puerto()
    if not puerto:
        sys.exit("No encuentro el ESP32 por USB. Revisa el cable (de datos) y prueba --lista.")
    app = App(puerto)
    print("Listo. Toca el Launchpad. Ctrl+C para salir.")
    try:
        while True:
            time.sleep(1)
            app.enviar()                                 # cada segundo repite el estado
    except KeyboardInterrupt:
        app.cerrar()
        print("\nchao")


if __name__ == "__main__":
    main()
