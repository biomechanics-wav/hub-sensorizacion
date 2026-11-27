# taller_garden 1.6

Firmware único para las 10 plantas del taller. Nadie edita código: WiFi, código de planta, clave de la placa y calibración del suelo se ingresan en el portal del ESP32.

## Compilar
- Placa: ESP32 Dev Module (core «esp32 by Espressif» 2.0.17 recomendado)
- Archivos: `taller_garden.ino` + `portal_estilo.h` en la misma carpeta
- Librerías: WiFiManager (tzapu, 2.0.17+), DHT sensor library (Adafruit), Adafruit Unified Sensor
- El anon key público del sitio ya está puesto (es la misma llave pública que usa la web): se compila tal cual.

## Cableado
| Sensor | Pin | Notas |
| --- | --- | --- |
| Suelo capacitivo | GPIO 34 | VCC 3V3, GND |
| DHT22 | GPIO 25 | + 3V3, − GND, 10 kΩ a 3V3 si no la trae |
| Electrodo ECG en la hoja (caimán) | GPIO 4 | sin resistencia; touch + conductividad |

## Portal
- Se abre solo la primera vez o si no conecta a la red. También: BOOT 3 s, o `p` en el monitor serie.
- Red: `biomechanics-<código>` (o `biomechanics-XXXX` sin código), clave `biomechanics`, página 192.168.4.1.
- Primera página: la placa en vivo (suelo, aire y hoja, cada 1 s, desde `/vivo`) para comprobar el cableado antes de configurar. La hoja calibra su basal 2,5 s al abrir («calibrando: no toques la hoja»), luego muestra la **señal** (en los cientos, unos 200 a 700 con el electrodo puesto), el basal y si está **tocada / no tocada**. «recalibrar hoja» (`/calibrar`) vuelve a medir el basal, igual que `b` por el cable. Si la señal queda cerca de 0, el cable del pin de la hoja puede estar tocando GND.
- **Sensibilidad del toque**: barra en esa misma página. Es cuánto tiene que bajar la señal, en % del basal, para contar como tocada. Si marca tocada sola, muévela a la derecha. Se guarda en la placa (también `+`/`-` en el monitor serie).
- **Conectar paso a paso (5 pasos)**: 1) elegir la red WiFi o escribir su nombre (solo 2,4 GHz), 2) clave del WiFi, 3) código de planta (`fv-xxxx`), 4) clave de la placa (8 caracteres), 5) revisar y conectar, con la calibración del suelo seco / mojado como opción. Si es el hotspot del mismo celular, se enciende al final y se aprieta EN.
- Al salir del portal y empezar el ciclo, la placa vuelve a calibrar el basal 2,5 s.

## Envío
POST a `rpc/jardin_planta_lectura` cada 30 s y al instante con cada toque (mínimo 2,5 s entre envíos). Si la web responde `clave` o `revocada`, se reabre el portal.
`arco` = fracción del día local (0 = medianoche) y `fase` = una de 5 fases según esa hora, así todas las plantas comparten fase.

## Monitor serie (115200)
`b` calibrar tacto · `+`/`-` sensibilidad · `i` info · `p` portal · `r` reiniciar

## Estado
Revisado con un compilador de escritorio usando stubs de las librerías. Aún no se compila con el toolchain real del ESP32 ni se prueba en una placa.

## Probar los sensores
En `../prueba_sensores/prueba_sensores.ino` hay un sketch corto, sin wifi, que muestra por el Monitor Serie (115200) el suelo, el aire y la hoja cada 2 s, con la misma calibración del basal y detección de toque. Avisa si un sensor no tiene señal. Después de probar, vuelve a cargar `taller_garden`.
