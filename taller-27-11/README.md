# Taller de biosensores · 27 de noviembre de 2026

Cada participante armó una pequeña central de monitoreo para un *Philodendron bipennifolium aurea* y la conectó a un jardín virtual compartido en [biomechanics.cl/jardin](https://biomechanics.cl/jardin). Las placas llegaron precargadas y todo se configuró desde el celular; este material es para quien quiera ver o modificar el código.

## Carpetas

| Carpeta | Para qué |
| --- | --- |
| [`firmware/taller_garden/`](firmware/taller_garden/) | Firmware del taller (versión **1.3**). Lee los sensores y envía las lecturas a la web. Incluye su propio `LEEME.md`. |
| [`firmware/prueba_sensores/`](firmware/prueba_sensores/) | Sketch corto, sin WiFi, para revisar el cableado por el Monitor Serie. Al terminar, vuelve a cargar `taller_garden`. |

## Cableado

Alimenta los rieles de la protoboard con **3V3** y **GND** de la placa, y conecta:

| Sensor | Señal → pin ESP32 | Alimentación | Notas |
| --- | --- | --- | --- |
| Humedad de suelo (capacitivo) | AOUT → **GPIO 34** (D34) | VCC a 3V3, GND a GND | v1.2 y v2.0 calibran distinto: se ajusta en el portal (suelo seco / mojado). |
| DHT22 (aire) | OUT → **GPIO 25** (D25) | + a 3V3, − a GND | Si el módulo no trae resistencia, agrega 10 kΩ entre GPIO 25 y 3V3. |
| Electrodo en la hoja | caimán → **GPIO 4** (D4) | — | Sin resistencia. De la misma lectura salen el toque y la conductividad. |

Guía paso a paso con dibujos: [biomechanics.cl/jardin/montaje](https://biomechanics.cl/jardin/montaje) (pide un código que se entrega en el taller).

## Conectar la placa (sin computador)

1. Enchufa la placa. En el celular aparece la red **biomechanics-…**, clave **biomechanics**.
2. Se abre el portal (o entra a **192.168.4.1**). Arriba se ven los sensores en vivo.
3. Elige tu WiFi (solo 2,4 GHz; en iPhone activa «Maximizar compatibilidad» si usas hotspot) y escribe el código de la planta y la clave de la placa que entrega la web al sembrar la planta.
4. Para cambiar de red más tarde: mantén **BOOT** apretado 3 segundos y el portal se abre de nuevo.

## Cargar el firmware desde el computador

Sigue la sección *Preparar el computador* del [README principal](../README.md), abre `firmware/taller_garden/taller_garden.ino` (con `portal_estilo.h` en la misma carpeta) y súbelo. Monitor Serie a 115200: `b` calibrar el toque · `+`/`-` sensibilidad · `i` info · `p` portal · `r` reiniciar.
