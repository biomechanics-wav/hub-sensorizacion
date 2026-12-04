# Raíces de luz · versión simple (solo color)

Launchpad X por USB al PC → `raices_simple.py` → un ESP32 por USB → radio (ESP-NOW) → los ESP32 del techo con sus tiras.
Sin plantas, sin DHT, sin audio y sin panel.

## ESP32: el mismo código para todos (`raices_simple/raices_simple.ino`)
Cambia solo `LEDS` arriba del archivo:
| Placa | `LEDS` |
|---|---|
| Tira de 5 m | `300` |
| Tira corta de 2 m | `120` |
| La que va por USB al PC, sin tira | `0` |

`TIRA_POR_USB 1` si la tira sale del VIN/USB-C (máx 400 mA), `0` con fuente de 10 A.
Placa «ESP32 Dev Module», core esp32 2.0.17, librería FastLED. Tira: verde a D16, GND común.
Sin PC, cada tira prende sola en ámbar respirando.

## PC
```
pip3 install mido python-rtmidi pyserial
python3 raices_simple.py
```
Cierra el Monitor Serie de Arduino y Ableton antes de correrlo.

## Launchpad
- Filas 8 a 4 (las cinco de arriba): 40 colores.
- Fila 3: fijo · respira · ola · arcoíris · chispas · latido · cometa · apagar.
- Fila 2: velocidad. Fila 1 (abajo): brillo.
