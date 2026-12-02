# hub-sensorización · biomechanics

Firmware, guías y recursos abiertos de sensorización de plantas de la comunidad **biomechanics** ([biomechanics.cl](https://biomechanics.cl)).

Aquí se publica lo que se puede compartir: sketches para ESP32, esquemas de cableado y materiales de los talleres. Cada taller o proyecto vive en su propia carpeta.

## Contenido

| Carpeta | Qué hay |
| --- | --- |
| [`taller-27-11/`](taller-27-11/) | Taller de biosensores del 27 de noviembre de 2026: firmware `taller_garden`, sketch `prueba_sensores`, cableado y pines. |
| [`lush-raices/`](lush-raices/) | Raíces de luz en la tienda LUSH: firmware `lush_raices` (tacto y conductividad en dos hojas, tira WS2812B, ecos entre plantas por ESP-NOW). |

## Hardware base

- ESP32 DevKit de 30 pines (USB-C)
- Sensor capacitivo de humedad de suelo (v1.2 o v2.0)
- DHT22 (temperatura y humedad del aire), módulo de 3 patas
- Electrodo ECG + cable caimán en una hoja (toque y conductividad de la planta)
- Protoboard y cables dupont

## Preparar el computador (Arduino IDE)

1. Instala **Arduino IDE 2.x**.
2. En *Gestor de placas* instala **esp32 by Espressif**, versión **2.0.17** (recomendada; las versiones 3.x aún no están probadas con estos sketches).
3. Elige la placa **ESP32 Dev Module** y el puerto USB de tu placa.
   Si el puerto no aparece, instala el driver **CP210x** o **CH340** (depende del chip USB de tu placa).
4. En *Gestor de librerías* instala:
   - **WiFiManager** (tzapu) 2.0.17
   - **DHT sensor library** (Adafruit)
   - **Adafruit Unified Sensor** (Adafruit)
5. Abre el sketch desde su carpeta (el IDE necesita que el `.ino` esté en una carpeta con su mismo nombre) y súbelo.
6. Abre el **Monitor Serie a 115200** para ver lo que hace la placa.

## Seguridad

Este repositorio es público. No contiene claves de WiFi ni credenciales privadas: cada placa recibe su red y su clave desde un portal en el celular, y queda guardada solo en la placa. La única llave incluida es la llave pública (`anon`) del sitio, la misma que ya es pública en la web; las lecturas de cada planta además exigen la clave de su placa.

## Licencia y uso

Material compartido por biomechanics para aprender y experimentar. Si lo usas o lo adaptas, cuéntanos.
