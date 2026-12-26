# Proyecto Satélite - Grupo 3 (2026-2027)

![Versión 4](https://img.shields.io/badge/versi%C3%B3n-4-brightgreen)
[![Daniel](https://img.shields.io/badge/Daniel-daniel.martinez.foix%40estudiantat.upc.edu-blue?logo=maildotru&logoColor=white)](mailto:daniel.martinez.foix@estudiantat.upc.edu)
[![Ramon](https://img.shields.io/badge/Ramon-ramon.alamus%40estudiantat.upc.edu-blue?logo=maildotru&logoColor=white)](mailto:ramon.alamus@estudiantat.upc.edu)
[![Alexis](https://img.shields.io/badge/Alexis-alexis.caringal%40estudiantat.upc.edu-blue?logo=maildotru&logoColor=white)](mailto:alexis.caringal@estudiantat.upc.edu)

Este repositorio contiene el código final (Versión 4) de nuestro proyecto de satélite con estación de tierra, desarrollado en la asignatura de **Ciencias de la Computación** del **Grado en Ingeniería de Satélites** (EETAC - UPC).

* **Integrantes:** Daniel Martínez Foix, Ramon Alamús y Alexis Caringal.
* **Profesores:** Miguel Valero García y Juan López Rubio.

El sistema permite medir datos ambientales y de distancia desde un Arduino que actúa como satélite, enviarlos de forma inalámbrica mediante LoRa a un Arduino en tierra y visualizarlos en tiempo real desde un ordenador con Python.

## Videos demostrativos
### 1. Proyecto en práctica:
[<img width="5334" height="3000" alt="Guion de Presentación_ Proyecto Satélite_page-0001" src="https://github.com/user-attachments/assets/9b53b825-a97e-4f59-b2cd-aff04bec7c2a" />](https://drive.google.com/file/d/1oWDw-AFBPQsEYqPG0r_dwk_C2jEfWgUL/view?usp=sharing)

### 2. Explicación de las funciones del proyecto:
[<img width="5334" height="3000" alt="Proyecto Satélite — Estación de Tierra y Enlace_page-0001" src="https://github.com/user-attachments/assets/e394142c-ad56-462f-8d76-c8d2ab95b60b" />](https://drive.google.com/file/d/1UoDz8jjijiHTCsRaxw72QOwIGk1vTqiB/view?usp=sharing)


## Arquitectura y bloques funcionales (basado en el código final)

Dado que este repositorio recoge la versión final del proyecto, a continuación se detallan sus tres grandes bloques funcionales:

### 1. Enlace básico y telemetría de sensores (`satelite.ino` y `Arduino-tierra.ino`)
* **Lectura ambiental (DHT11):** el satélite lee humedad y temperatura en el pin 2 con un intervalo configurable (por defecto `3000 ms`), y envía una alerta de tipo `3` con código `1` si el sensor falla durante `5000 ms` (`DHT_ERR_TIMEOUT_MS`).
* **Cálculo de media y límite de temperatura:** puede ejecutarse en el satélite (media móvil de las últimas 10 lecturas y alerta tipo `3` código `2` si supera `limiteTemp` 3 veces seguidas) o en la estación de tierra.
* **Radar ultrasónico y servomotor:** dos sensores de ultrasonidos (pines 6/7 y 8/9) miden distancias cada `5000 ms` (`RADAR_INTERVAL_MS`) mientras un servomotor en el pin 3 barre ángulos de 0° a 180° en pasos de 10° cada segundo (`SERVO_STEP_MS`), enviando tramas de tipo `4` con las dos distancias y el ángulo actual.
* **Simulación orbital:** cada `10000 ms` (`ORBIT_UPDATE_MS`), el satélite calcula su posición `(x, y, z)` con `ALTITUDE = 400000.0` m y compresión temporal `TIME_COMPRESSION = 90.0`, y la envía en tramas de tipo `7` (tres enteros de 4 bytes en *big-endian*).
* **Heartbeat y detección de desconexión:** el satélite envía un latido (`tipo = 0`) cada `3000 ms` (`HEARTBEAT_MS`); si la estación de tierra pasa `10000 ms` (`TIMEOUT_MS`) sin recibir nada, enciende el LED de error (pin 12) y envía al PC la alerta `{2, 3, 0}`.

### 2. Interfaz gráfica y registro en PC (`Control.py`)
* **Conexión serie y modo simulación:** se conecta por `COM4` a 9600 baudios; si no hay Arduino conectado o se pasan los argumentos `--sin-arduino`, `--sim` o `--no-serial`, permite funcionar en modo simulado generando órbita, temperatura y radar sintéticos.
* **Pestaña "Temperatura y humedad":** incluye botones de iniciar, pausar y reanudar, campo para modificar el periodo (entero entre 1 y 255 s), selección para calcular la media en tierra o en el satélite, deslizador de temperatura límite (0 a 100 °C) y gráfica en vivo con Matplotlib.
* **Pestaña "Archivo .txt (Eventos)":** guarda automáticamente alertas, comandos y observaciones con fecha y hora en `eventos.txt`, y permite filtrar por tipo (Alertas, Comandos, Observaciones), fecha (`dd/mm/aaaa`) y hora (`hh:mm`).
* **Pestaña "Radar y Órbita 3D":** muestra el gráfico polar del radar con las últimas 8 lecturas, controles para fijar un ángulo (0°–180°) o reiniciar la rotación (comando `4, 255`), un mapa 2D con la traza terrestre (longitud/latitud) y una esfera 3D con la órbita del satélite usando la textura `a.jpg`.

### 3. Protocolo de comunicaciones, cifrado y turnos (v4)
* **Formato de trama:** por USB entre el PC y el Arduino de tierra se usa `[len][tipo][datos...]`, mientras que por radio LoRa (`SoftwareSerial` en pines 10 y 11 a 9600 baudios) se envían tramas fijas de `[16][16 bytes cifrados]`.
* **Cifrado AES-256 con PKCS#7 y checksum:** tanto el satélite como tierra comparten una clave `AES_KEY` de 32 bytes; antes de cifrar se añade un byte de *checksum* (suma módulo 256) y relleno PKCS#7 hasta completar 16 bytes, de modo que el Arduino de tierra actúa como pasarela criptográfica.
* **Sistema de turnos, baliza y cola de comandos con ACK:**
  * El satélite abre una ventana de escucha (`RX_WINDOW_MS = 350 ms`) tras cada transmisión y envía una baliza de turno (`tipo = 6`) cada `TURN_BEACON_MS = 1500 ms` si no ha transmitido nada.
  * El Arduino de tierra almacena los comandos del PC en una cola circular (`MAX_COLA = 8`), espera `TX_SLOT_DELAY_MS = 90 ms` tras recibir una trama o baliza para transmitir sin colisiones, y reintenta hasta `MAX_REINTENTOS = 5` veces si no recibe el `ACK` (`tipo = 8`) en `ACK_TIMEOUT_MS = 1200 ms`.

## Evolución del proyecto

A lo largo de la asignatura, el proyecto ha ido creciendo en cuatro versiones progresivas:

* **Versión 1 – Base de comunicaciones y telemetría:** Primer montaje entre el satélite, la estación de tierra y el PC. Lectura de temperatura y humedad con el sensor **DHT11**, envío de datos por puerto serie y enlace LoRa, control básico desde la interfaz (iniciar, pausar, reanudar y cambiar el periodo de envío) y representación gráfica en tiempo real.
* **Versión 2 – Alertas, medias y registro de eventos:** Se añadió el cálculo de la media móvil de temperatura (configurable entre el satélite y la estación de tierra), el control del límite máximo con alertas (fallo de sensor, pérdida de señal y exceso de temperatura) y la pestaña del historial en `eventos.txt` con filtros por tipo, fecha y hora.
* **Versión 3 – Radar ultrasónico y simulación orbital:** Integración del doble sensor ultrasónico sobre un **servomotor** con gráfica de radar en la interfaz (con modo de barrido automático y ángulo manual) y el simulador de órbita circular en 3D con la trayectoria del satélite.
* **Versión 4 – Seguridad, turnos y rediseño final:** Incorporación del cifrado AES-256 con PKCS#7 y *checksum*, el sistema de turnos con balizas y confirmaciones (`ACK`), el rediseño oscuro de la interfaz, el mapa 2D de la traza terrestre y el modo de simulación sin hardware (`--sim`).

## Estructura de la comunicación

* **Satélite <-> Tierra (LoRa):** `[16][16 bytes cifrados AES-256]`
* **Tierra <-> PC (USB a 9600 baudios):** `[len][tipo][datos...]`

Tipos de trama principales:

* `0`: Latido (*heartbeat*) del satélite.
* `1`: Datos de temperatura y humedad (y media opcional).
* `2`: Configuración de dónde calcular la media (tierra o satélite) y límite de temperatura.
* `3`: Alertas (`0`: sin señal del satélite, `1`: fallo del sensor DHT11, `2`: límite de temperatura superado).
* `4`: Datos del radar (distancias y ángulo) / orden para mover el servomotor.
* `5`: Cambio de periodo de envío de temperatura y humedad.
* `6`: Baliza de turno del satélite.
* `7`: Coordenadas orbitales `(X, Y, Z)`.
* `8`: Confirmación (`ACK`) de comando recibido.

## Cómo ejecutar el programa

### 1. Hardware (Arduinos)
Carga el código del satélite en el Arduino correspondiente (`satelite.ino`) y el de la estación de tierra en el Arduino conectado al PC (`Arduino-tierra.ino`). Asegúrate de tener instaladas las librerías de Arduino necesarias (`Crypto`/`AES`, `DHT` y `Servo`).

### 2. Interfaz en PC (`Control.py`)
Necesitas Python 3 con las siguientes librerías instaladas:

```bash
pip install pyserial numpy pillow matplotlib
```

Para iniciar con el Arduino conectado (ajusta `SERIAL_DEVICE = "COM4"` en el código si usas otro puerto):

```bash
python Control.py
```

Para probar la interfaz sin ningún Arduino conectado:

```bash
python Control.py --sim
```

> **Nota:** Para que se vea la textura de la Tierra en el mapa 2D y el globo 3D, coloca una imagen llamada `a.jpg` en la misma carpeta que `Control.py`. Si no está, el programa seguirá funcionando con una textura neutra.

El montaje del Arduino satélite es el siguiente:
<img width="1487" height="640" alt="Captura desde 2026-12-21 19-45-01" src="https://github.com/user-attachments/assets/53ee8824-a758-49da-b8ab-51259c35f379" />

El montaje del Arduino tierra és el siguiente:
<img width="1499" height="722" alt="Captura desde 2026-12-21 19-45-13" src="https://github.com/user-attachments/assets/fd3be364-5e85-45b9-9a4c-bbc303e0b680" />


## Repositorio

Puedes consultar el código y el historial completo en:

https://github.com/flimeyy/Projecte-Sat-lit-Grup3-2026-2027
