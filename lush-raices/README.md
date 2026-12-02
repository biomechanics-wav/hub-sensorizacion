# LUSH · Raíces de luz

Instalación de plantas sensorizadas en la tienda LUSH (diciembre 2026). Cada planta tiene un ESP32, dos hojas con electrodo (tacto y conductividad) y una tira WS2812B que sube de la maceta al techo. Las placas se avisan los toques entre ellas por ESP-NOW, sin router.

## Firmware

| Carpeta | Qué es |
| --- | --- |
| [`firmware/lush_raices/`](firmware/lush_raices/) | Firmware de las tres plantas, `raices 2.0` |
| [`firmware/raices_puente/`](firmware/raices_puente/) | ESP32 #4: la antena del booth, conectada por USB al PC |
| [`booth/`](booth/) | App del PC: audio por la entrada aux, Launchpad X y panel en el navegador |
| [`LEEME_ESPNOW.md`](LEEME_ESPNOW.md) | Cómo se habla el sistema y cómo ponerlo en marcha, paso a paso |

Arriba del sketch de las plantas, en «LO ÚNICO QUE CAMBIA», se ajustan estos valores por placa:

| Valor | Qué es |
| --- | --- |
| `ESQUINA` | 1, 2 o 3: cuál planta es. |
| `CON_DHT` | 1 solo en la placa que tiene el sensor de temperatura y humedad (GPIO 25). |
| `TIRA_POR_USB` | 0 = tira con fuente 5 V 10 A (límite 5000 mA) · 1 = tira desde el VIN/USB-C del ESP32 (límite 400 mA, se ve tenue). |
| `REPETIDOR` | 1 en la planta más cerca del booth si el puente no alcanza a todas. |

Placa **ESP32 Dev Module**, core esp32 **2.0.17**, librería **FastLED** (y DHT sensor library + Adafruit Unified Sensor si `CON_DHT 1`). Monitor Serie a 115200.

## Montaje en la tienda (2 dic 2026)

| Placa | Tira | Dónde termina su punta | DHT |
| --- | --- | --- | --- |
| `ESQUINA 1` | 5 m (300 LED) | se junta con la punta de la tira 3 | sí, `CON_DHT 1` |
| `ESQUINA 2` | 5 m (300 LED) | en la planta 3 | no |
| `ESQUINA 3` | corta, 2 m (120 LED) | se junta con la punta de la tira 1 | no |

Desde la 2.0 las tres tiras son un solo camino de 720 LED: planta 2 → planta 3 → unión ← planta 1. Un toque en la 1 o la 2 viaja hacia la 3; un toque en la 3 sale hacia la 1 y la 2 a la vez, y al llegar deja un halo. Si cambia el montaje, se ajusta `METROS` y el orden de los tramos en `setup()`.

## Conexiones (DevKit 30 pines, USB-C, CH340)

| Qué | Pin |
| --- | --- |
| DIN de la tira (verde, cable corto) | **D16** (fila de abajo, entre D4 y D17) |
| Hoja 1 (caimán + electrodo ECG) | **D4** |
| Hoja 2 (caimán + electrodo ECG) | **D27** |
| GND de la tira | un **GND** del ESP32 (tierra común) |

Energía, opción A (recomendada): ESP32 por su USB-C a un cargador; tira con 5V y GND de la fuente de 10 A, y GND de la fuente unido al GND del ESP32. El + de la fuente no va al VIN.
Energía, opción B: todo por el USB-C; 5V de la tira al VIN y `TIRA_POR_USB 1`.

## Consola

`b` recalibrar tacto (manos fuera 2,5 s) · `+` / `-` sensibilidad · `i` estado · `e` lo que llega del booth · `t` lecturas de los pines touch.
