# LUSH · Raíces de luz

Instalación de plantas sensorizadas en la tienda LUSH (diciembre 2026). Cada planta tiene un ESP32, dos hojas con electrodo (tacto y conductividad) y una tira WS2812B que sube de la maceta al techo. Las placas se avisan los toques entre ellas por ESP-NOW, sin router.

## Firmware

[`firmware/lush_raices/lush_raices.ino`](firmware/lush_raices/lush_raices.ino) · versión `raices 1.1`

Arriba del sketch, en «LO ÚNICO QUE CAMBIA», se ajustan tres valores por placa:

| Valor | Qué es |
| --- | --- |
| `ESQUINA` | 1 rosado · 2 lima · 3 turquesa · 4 violeta (manguera de 2 m). Cada planta con un número distinto. |
| `CON_DHT` | 1 solo en la placa que tiene el sensor de temperatura y humedad (GPIO 25). |
| `TIRA_POR_USB` | 0 = tira con fuente 5 V 10 A (límite 5000 mA) · 1 = tira desde el VIN/USB-C del ESP32 (límite 400 mA, se ve tenue). |

Placa **ESP32 Dev Module**, core esp32 **2.0.17**, librería **FastLED** (y DHT sensor library + Adafruit Unified Sensor si `CON_DHT 1`). Monitor Serie a 115200.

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

`b` recalibrar tacto (manos fuera 2,5 s) · `+` / `-` sensibilidad · `i` estado · `t` lecturas de los pines touch.
