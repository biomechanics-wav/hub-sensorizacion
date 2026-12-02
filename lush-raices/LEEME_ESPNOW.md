# Cómo se habla el sistema (ESP-NOW), paso a paso

## Qué es ESP-NOW

Es una radio directa entre ESP32 que usa el mismo chip del Wi-Fi, pero **sin router y sin internet**. Cada placa grita su mensaje a todas las demás (dirección `FF:FF:FF:FF:FF:FF`, «broadcast») y las que estén cerca lo escuchan. No hay que emparejar nada ni anotar direcciones MAC: basta con que todas estén en el **mismo canal (1)** y tengan el **mismo firmware** (los mensajes empiezan con `R2`; si una placa tiene otra versión, sus mensajes se ignoran).

Alcance típico dentro de una tienda: 20 a 50 m, menos si hay muros o metal entre medio.

## Quién habla con quién

```
PC del booth ──USB──▶ ESP32 #4 (puente) ))) radio ((( planta 1 · planta 2 · planta 3
                                              las plantas también se hablan entre ellas
```

| Mensaje | Lo manda | Cada cuánto | Para qué |
| --- | --- | --- | --- |
| `ESTADO` | puente | 5 por segundo (y repite cada 0,5 s) | escena, giro de la paleta, ola de color, brillo, energía, suavidad, interruptores, BPM |
| `LATIDO` | puente | en cada golpe del track | el pulso que sale de las plantas |
| `RAFAGA` | la planta tocada (o el puente con un destello a mano) | en cada toque y cada 0,25 s mientras la mano sigue | el destello que recorre el camino |
| `PLANTA` | cada planta | cada 1 s | su conductividad, toques y (la 1) temperatura y humedad |

Cada placa simula el camino completo de 720 LED y dibuja solo su tramo. Cuando llega un `RAFAGA`, todas parten el mismo destello al mismo tiempo (con la misma «semilla»), así se ve continuo al pasar de una tira a otra. El retardo de la radio es de pocos milisegundos.

Si el puente se calla por 10 s, cada planta sigue sola en escena folk con respiración, tacto y halos.

## Puesta en marcha

### 1. Las plantas

1. Abre `firmware/lush_raices/lush_raices.ino`. Arriba, en «LO ÚNICO QUE CAMBIA»:
   - planta 1: `ESQUINA 1`, `CON_DHT 1`
   - planta 2: `ESQUINA 2`, `CON_DHT 0`
   - planta 3: `ESQUINA 3`, `CON_DHT 0`
   - `TIRA_POR_USB` como la tengas (1 = por el USB-C).
2. Carga cada una (ESP32 Dev Module, core 2.0.17). En el Monitor Serie (115200) tiene que salir:
   ```
   Planta 3 · 120 LEDs · camino g 300..419 de 720 · DHT no · repetidor no
   [esp-now] listo · canal 1 · mi MAC ...
   ```
   Revisa que el tramo `g` sea: planta 2 → `0..299`, planta 3 → `300..419`, planta 1 → `420..719`.
3. Prueba sin booth: toca la planta 1. En las tres placas tiene que verse el destello viajando hacia la planta 3 y el halo al llegar.

### 2. El puente (ESP32 #4)

1. Carga `firmware/raices_puente/raices_puente.ino` en el cuarto ESP32. No lleva nada conectado, solo el USB al PC.
2. Abre el Monitor Serie a 115200 y presiona EN. Tiene que decir:
   ```
   # PUENTE raices 2.0 · canal 1 · MAC ... · esp-now OK
   ```
3. Escribe `?` y Enter. Con las plantas encendidas responde algo como:
   ```
   # planta 1: la escuché hace 420 ms
   # planta 2: la escuché hace 130 ms
   # planta 3: la escuché hace 760 ms
   ```
   Si una dice «nunca la he escuchado», mira la sección **Distancia**.
4. **Cierra el Monitor Serie** (si queda abierto, la app no puede usar el puerto).

### 3. La app del PC

1. Una vez, en la Terminal:
   ```
   cd lush-raices/booth
   python3 -m pip install -r requirements.txt
   ```
2. Conecta el cable del mixer a la entrada aux del PC, el Launchpad X por USB-C y el puente por USB.
3. Mira qué hay:
   ```
   python3 raices_booth.py --lista
   ```
   Anota el número de la entrada de audio (la aux) y el puerto del puente.
4. Arranca:
   ```
   python3 raices_booth.py --audio 2
   ```
   (cambia el 2 por tu entrada). Se abre el panel en `http://127.0.0.1:8765`. La primera vez macOS pide permiso de micrófono para la Terminal: acéptalo, es lo que deja leer la entrada aux.
5. Comprueba en una planta, escribiendo `e` en su Monitor Serie:
   ```
   [booth] hace 180 ms · escena 0 · giro 0 · mezcla 153 · brillo 204 · ...
   ```
   Y al tocar una planta, la app escribe `tocaron la planta 1 (hoja 1)`.

## Distancia

Si el puente no alcanza a alguna planta:

1. Acerca el puente (un cable USB largo ayuda) o súbelo: la altura mejora mucho la señal.
2. Si aún no llega, pon `REPETIDOR 1` en la planta que esté más cerca del booth y vuelve a cargarla. Esa planta repite cada mensaje una vez; las demás reconocen los repetidos y no los procesan dos veces.

## Problemas frecuentes

| Qué pasa | Qué revisar |
| --- | --- |
| La planta dice `booth sola` con `i` | El puente no llega o la app no está corriendo. `?` en el puente; `e` en la planta. |
| La app dice `PUENTE: no encuentro el ESP32 puente` | El Monitor Serie del IDE tiene el puerto tomado, o falta `--puerto /dev/cu.usbserial-…`. |
| La app dice `LAUNCHPAD: no encuentro el Launchpad X` | Cable USB-C de datos; cierra Ableton u otro programa que lo esté usando. |
| La tonalidad no cambia | El audio llega muy bajo: sube la salida del mixer. La tonalidad necesita ~6 s estables para cambiar. |
| El destello salta entre tiras | Alguna placa con `ESQUINA` o `METROS` distintos: revisa el tramo `g` al encender. |
| Una planta no reacciona a otra | Distinta versión de firmware: carga la 2.0 en las tres. |

## El mensaje por dentro

Un solo formato de 39 bytes para todo (`struct Msg`, igual en `lush_raices.ino` y `raices_puente.ino`): cabecera `R2` + tipo + quién lo manda (0 = puente, 1-3 = plantas) + saltos + número de mensaje, y después los campos de cada tipo. Si cambias el struct, cámbialo en los dos archivos y vuelve a cargar las cuatro placas.

Órdenes del PC al puente (texto, una por línea), por si quieres probar a mano desde el Monitor Serie:

```
S 3 0 200 2 1 8000 200 180 128 511 1200   ← escena disco, nueva ola desde la planta 1
D 3                                       ← destello a mano desde la planta 3
L 255                                     ← un latido
```
