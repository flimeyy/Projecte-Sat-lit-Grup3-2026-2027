# ==============================================================================
# ESTACIÓN DE TIERRA - INTERFAZ DE CONTROL DEL SATÉLITE (PYTHON + TKINTER)
# ==============================================================================
# ¿Qué hace este programa?
#   1. Abre una ventana con 3 pestañas: temperatura/humedad, historial de eventos
#      (.txt) y radar de ultrasonidos + órbita del satélite en 2D y 3D.
#   2. Habla por cable USB (puerto serie) con el "Arduino de Tierra".
#   3. Permite probar el proyecto sin hardware usando --sin-arduino, --sim o
#      --no-serial en la línea de comandos.
#
# FORMATO DE TRAMA (con el Arduino de Tierra, en ambos sentidos): [len][tipo][datos...]
#   - len: cuántos bytes vienen después de ese byte.
#   - tipo: código de mensaje (por ejemplo, 1 = temperatura/humedad, 4 = radar,
#     7 = posición orbital).
# NOTA DE SEGURIDAD: El enlace inalámbrico LoRa entre Tierra y el Satélite opera
# cifrado con AES-256 (bloques de 16 bytes + relleno PKCS#7). El Arduino de
# Tierra actúa como enlace entre el ordenador para desencriptar el mensaje.

# --- 1. IMPORTACIÓN DE LIBRERÍAS ---
import math                         # Funciones trigonométricas e hipotenusa para órbita y radar
import os                           # Cierre limpio del proceso al destruir la ventana
import queue                        # Colas seguras para comunicar hilos secundarios con la interfaz
import struct                       # Desempaquetado de enteros de 32 bits enviados por el satélite
import sys                          # Lectura de argumentos de inicio (--sim, --sin-arduino, etc.)
import threading                    # Hilos en segundo plano para no congelar la ventana
import time                         # Pausas y control de tiempo entre comandos
from dataclasses import dataclass   # Estructura sencilla para representar eventos del .txt
from datetime import datetime       # Fecha y hora actuales para el registro de eventos
import tkinter as tk                # Interfaz gráfica principal
import tkinter.font as tkfont       # Configuración de la fuente por defecto de Tkinter
from tkinter import messagebox, ttk # Ventanas emergentes y pestañas (Notebook)
import numpy as np                  # Cálculos numéricos y mallas para el globo 3D y mapa 2D
import serial                       # Comunicación por puerto serie (USB) con Arduino
from PIL import Image               # Carga de la textura del planeta Tierra (a.jpg)
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg  # Incrustar gráficas en Tkinter
from matplotlib.figure import Figure
from matplotlib.lines import Line2D
from matplotlib.patches import Circle

# --- 2. PALETA DE COLORES DE LA INTERFAZ ---
BG_SPACE = "#05070f"         # Fondo principal oscuro (espacio)
BG_PANEL = "#0b1020"         # Fondo de paneles y marcos
BG_INPUT = "#10182b"         # Fondo de cuadros de texto y entradas
BG_TAB_INACTIVE = "#131c31"  # Color de pestañas y filtros inactivos
BORDER_COLOR = "#1f2e4a"     # Bordes sutiles de paneles y cuadrículas
FG_TEXT = "#e6f1ff"          # Color principal del texto
FG_MUTED = "#9fb3c8"         # Color secundario para etiquetas y ejes
ACCENT_CYAN = "#38bdf8"      # Azul cian para títulos de sección
ACCENT_GOLD = "#ffe600"      # Amarillo dorado para resaltar órbita y media
ACCENT_ORANGE = "#ff7b00"    # Naranja para el halo de la trayectoria

# --- 3. CONFIGURACIÓN GENERAL Y VARIABLES GLOBALES ---
SERIAL_DEVICE = "COM4"        # Puerto USB donde suele conectarse el Arduino de Tierra (cambiar si es otro)
R_EARTH = 6371000.0           # Radio medio de la Tierra en metros (para normalizar la órbita a radios terrestres)
TEXTURE_PATH = "a.jpg"        # Imagen equirectangular de la Tierra para mapas 2D y globo 3D
EVENTS_FILE = "eventos.txt"   # Archivo de registro donde se guardan comandos, alertas y notas

# Si se lanza con uno de estos argumentos, se activa el modo simulación sin Arduino
MODO_SIN_ARDUINO = any(arg in ("--sin-arduino", "--sim", "--no-serial") for arg in sys.argv[1:])
mySerial = None                  # Objeto de conexión serie (se inicializa al arrancar)
serial_lock = threading.Lock()   # Candado para evitar que dos hilos usen el USB exactamente a la vez

# Estado compartido entre los botones de la interfaz y los hilos de lectura
media_tierra = 1                 # 1 = calcular media de temperatura en el PC; 0 = delegar al satélite
filtros_activos = {"Alerta": False, "Comando": False, "Observacion": False}

# Colas thread-safe: los hilos de lectura depositan aquí los datos y la UI los recoge sin bloquearse
cola_temp = queue.Queue()        # Datos de temperatura, humedad y alertas (tipos 1 y 3)
cola_radar = queue.Queue()       # Datos de los dos sensores ultrasónicos (tipo 4)
cola_orbita = queue.Queue()      # Coordenadas normalizadas (x, y, z) del satélite (tipo 7)

# Listas acumulativas para dibujar la estela del satélite en 3D y 2D
x_orbita, y_orbita, z_orbita = [], [], []
lon_orbita, lat_orbita = [], []

# Se abre en modo "a+" (añadir al final y permitir lectura) para conservar el historial
eventos_fp = open(EVENTS_FILE, "a+", encoding="utf-8")
hilo_temp_iniciado = False       # Evita lanzar más de un hilo para la gráfica de temperatura
hilo_radar_iniciado = False      # Evita lanzar más de un hilo para la gráfica del radar
medicion_activa = False          # En modo simulación, indica si está activa la telemetría

ultimo_envio_cmd = 0.0           # Marca de tiempo del último comando enviado por USB
MIN_GAP_CMD_S = 0.15             # Pausa mínima entre comandos (150 ms) para no saturar al Arduino


# --- 4. ESTRUCTURAS Y FUNCIONES AUXILIARES ---
@dataclass
class Evento:
    """Representa una línea ya separada del archivo eventos.txt para facilitar los filtros."""
    fecha: str
    hora: str
    tipo: str
    descripcion: str
    linea: str


def xyz_a_lonlat(xn: float, yn: float, zn: float) -> tuple[float, float]:
    """Convierte coordenadas cartesianas 3D (X, Y, Z) a longitud y latitud en grados."""
    # Calculamos la distancia desde el centro de la Tierra
    r_val = math.hypot(xn, yn, zn)
    if r_val == 0.0:
        return 0.0, 0.0
    # Se acota zn/r_val al rango [-1, 1] para evitar errores de redondeo en asin()
    lat = math.degrees(math.asin(max(-1.0, min(1.0, zn / r_val))))
    lon = math.degrees(math.atan2(yn, xn))
    return lon, lat


def comprobar_conexion_serie() -> bool:
    """Intenta abrir el puerto USB; si falla, pregunta si se desea continuar en modo simulación."""
    global MODO_SIN_ARDUINO, mySerial
    if MODO_SIN_ARDUINO:
        return True
    try:
        mySerial = serial.Serial(SERIAL_DEVICE, 9600, timeout=0.1, write_timeout=0.5)
        return True
    except Exception:
        # Creamos una ventana auxiliar oculta para poder mostrar el aviso antes de abrir la app
        root_dialogo = tk.Tk()
        root_dialogo.withdraw()
        continuar = messagebox.askyesno(
            parent=root_dialogo,
            title="Arduino no conectado",
            message="No hay un arduino disponible. ¿Continuar?",
        )
        root_dialogo.destroy()
        if continuar:
            MODO_SIN_ARDUINO = True
            mySerial = None
            return True
        return False


def enviar_comando(datos: list[int]) -> None:
    """Envía una trama de control al Arduino de Tierra (o actualiza el estado del simulador)."""
    global medicion_activa, ultimo_envio_cmd
    if not datos:
        return
    # Si no hay Arduino conectado, solo actualizamos la bandera local de simulación
    if MODO_SIN_ARDUINO or mySerial is None:
        if datos == [1, 1]:
            medicion_activa = True
        elif datos == [1, 0]:
            medicion_activa = False
        return
    # Bloqueamos el puerto serie para que nadie lea o escriba en medio de este envío
    with serial_lock:
        try:
            ahora = time.monotonic()
            espera = MIN_GAP_CMD_S - (ahora - ultimo_envio_cmd)
            if espera > 0:
                time.sleep(espera)
            # La trama empieza por su propia longitud seguida de los bytes de datos
            mySerial.write(bytes([len(datos)] + datos))
            mySerial.flush()
            ultimo_envio_cmd = time.monotonic()
            time.sleep(0.03)
        except Exception as exc:
            print("Error enviando comando por serie:", exc)


def registrar_evento(texto: str) -> None:
    """Escribe una línea con fecha y hora en eventos.txt y fuerza el guardado en disco."""
    stamp = datetime.today().strftime("%d/%m/%Y   %H:%M   ")
    eventos_fp.write(stamp + texto + "")
    eventos_fp.flush()


def mostrar_alerta_ui(kind: str, title: str, message: str) -> None:
    """Muestra un aviso emergente de forma segura desde un hilo secundario."""
    if not window.winfo_exists():
        return
    fn = messagebox.showerror if kind == "error" else messagebox.showwarning
    # window.after(0, ...) delega la ventana emergente al hilo principal de Tkinter
    window.after(0, lambda: fn(title=title, message=message))


# --- 5. HILOS DE LECTURA Y ACTUALIZACIÓN DE DATOS ---
def leer_linea() -> None:
    """Hilo en segundo plano: genera datos simulados o lee tramas entrantes del puerto USB."""
    paso_sim = 0
    while True:
        # Rama A: modo simulación (sin hardware conectado)
        if MODO_SIN_ARDUINO or mySerial is None:
            t = paso_sim * 0.15
            lat = 0.4 * math.sin(t)
            lon = t
            r_orb = 1.15
            # Generamos un punto en una órbita sinusoidal ficticia
            cola_orbita.put((
                r_orb * math.cos(lat) * math.cos(lon),
                r_orb * math.cos(lat) * math.sin(lon),
                r_orb * math.sin(lat),
            ))
            # Cada 5 pasos enviamos una lectura simulada de humedad y temperatura
            if medicion_activa and paso_sim % 5 == 0:
                cola_temp.put(["1", f"{55.0 + 10.0 * math.sin(t * 0.5):.1f}", f"{24.0 + 6.0 * math.cos(t * 0.4):.1f}"])
            # Cada 3 pasos enviamos una lectura simulada del radar
            if paso_sim % 3 == 0:
                ang_deg = (paso_sim * 15) % 360
                d1 = int(80 + 30 * math.sin(t))
                d2 = int(75 + 25 * math.cos(t))
                cola_radar.put(["4", str(d1), str(d2), str(ang_deg)])
            paso_sim += 1
            time.sleep(0.2)
            continue

        # Rama B: lectura real por cable USB desde el Arduino de Tierra
        try:
            with serial_lock:
                if mySerial.in_waiting > 0:
                    # El primer byte indica cuántos bytes forman el cuerpo del mensaje
                    b = mySerial.read(1)
                    n = b[0] if b else 0
                    datos = mySerial.read(n) if 0 < n <= 16 else b""
                    if len(datos) != n:
                        datos = b""
                else:
                    datos = None

            if not datos:
                time.sleep(0.01)
                continue

            tipo = datos[0]
            # Tipo 7: coordenadas X, Y, Z en metros (3 enteros con signo de 32 bits big-endian)
            if tipo == 7 and len(datos) >= 13:
                x_m, y_m, z_m = struct.unpack(">iii", datos[1:13])
                cola_orbita.put((x_m / R_EARTH, y_m / R_EARTH, z_m / R_EARTH))
                continue

            # Tipo 4: distancias de dos sensores ultrasónicos (2 bytes cada una) + ángulo del servo
            if tipo == 4 and len(datos) >= 6:
                d1 = int.from_bytes(datos[1:3], "big")
                d2 = int.from_bytes(datos[3:5], "big")
                trozos = ["4", str(d1), str(d2), str(datos[5])]
            else:
                # Resto de tramas (por ejemplo, tipo 1 de temperatura/humedad o tipo 3 de alerta)
                trozos = [str(v) for v in datos]

            if trozos[0] in ("1", "3"):
                cola_temp.put(trozos)
            elif trozos[0] == "4":
                cola_radar.put(trozos)
        except Exception as exc:
            print("Error leyendo puerto serie:", exc)
            time.sleep(0.05)


def actualizar_orbita() -> None:
    """Refresca periódicamente el mapa 2D y el globo 3D con las nuevas posiciones recibidas."""
    actualizado = False
    # Vaciamos todos los puntos que hayan llegado a la cola desde la última actualización
    while not cola_orbita.empty():
        xn, yn, zn = cola_orbita.get_nowait()
        x_orbita.append(xn)
        y_orbita.append(yn)
        z_orbita.append(zn)
        lon, lat = xyz_a_lonlat(xn, yn, zn)
        lon_orbita.append(lon)
        lat_orbita.append(lat)
        actualizado = True

    if actualizado and x_orbita:
        # Actualizamos la trayectoria y la posición actual en el globo 3D
        linea_orbita.set_data(x_orbita, y_orbita)
        linea_orbita.set_3d_properties(z_orbita)
        linea_orbita_halo.set_data(x_orbita, y_orbita)
        linea_orbita_halo.set_3d_properties(z_orbita)
        punto_actual._offsets3d = ([x_orbita[-1]], [y_orbita[-1]], [z_orbita[-1]])
        punto_actual_halo._offsets3d = ([x_orbita[-1]], [y_orbita[-1]], [z_orbita[-1]])

        # Ajustamos automáticamente el zoom del cubo 3D para que nunca se salga la órbita
        max_coord = max(
            1.2,
            max(abs(v) for v in x_orbita) * 1.1,
            max(abs(v) for v in y_orbita) * 1.1,
            max(abs(v) for v in z_orbita) * 1.1,
        )
        ax_esfera.set_xlim(-max_coord, max_coord)
        ax_esfera.set_ylim(-max_coord, max_coord)
        ax_esfera.set_zlim(-max_coord, max_coord)
        canvas_esfera.draw_idle()

        # En el mapa 2D insertamos NaN al cruzar ±180° para no dibujar una raya horizontal falsa
        lon_plot, lat_plot = [], []
        for idx, (lo, la) in enumerate(zip(lon_orbita, lat_orbita)):
            if idx > 0 and abs(lo - lon_orbita[idx - 1]) > 180.0:
                lon_plot.append(np.nan)
                lat_plot.append(np.nan)
            lon_plot.append(lo)
            lat_plot.append(la)

        linea_mapa_halo.set_data(lon_plot, lat_plot)
        linea_mapa.set_data(lon_plot, lat_plot)
        punto_mapa_halo.set_offsets([[lon_orbita[-1], lat_orbita[-1]]])
        punto_mapa.set_offsets([[lon_orbita[-1], lat_orbita[-1]]])
        ax_mapa.set_title(
            f"Traza terrestre 2D  |  Lon: {lon_orbita[-1]:+6.1f}°  Lat: {lat_orbita[-1]:+5.1f}°",
            fontsize=9,
            color=FG_TEXT,
        )
        canvas_mapa.draw_idle()

    # Volvemos a programar esta función dentro de 100 ms mientras la ventana siga abierta
    if window.winfo_exists():
        window.after(100, actualizar_orbita)


def recepcion() -> None:
    """Hilo de telemetría: construye la gráfica de temperatura/humedad y gestiona alertas."""
    temperaturas, ultimas_temps, humedades, medias, eje_x = [], [], [], [], []
    cont_medias = 0  # Cuenta cuántas veces seguidas la media supera el límite
    idx = 0          # Contador de muestras recibidas

    # Preparamos la figura de Matplotlib dentro de la pestaña 1
    fig_t = Figure(figsize=(6, 4), facecolor=BG_SPACE)
    ax_temp = fig_t.add_subplot(111, facecolor=BG_PANEL)
    ax_temp.set_xlim(0, 100)
    ax_temp.set_ylim(0, 100)
    ax_temp.grid(True, color=BORDER_COLOR, linestyle="--", alpha=0.55)
    for spine in ax_temp.spines.values():
        spine.set_color(BORDER_COLOR)
    ax_temp.tick_params(colors=FG_MUTED)
    ax_temp.set_title("Esperando datos de telemetría...", color=FG_TEXT)

    linea_temp, = ax_temp.plot([], [], color="#ff4d6d", linewidth=2, label="Temperatura")
    linea_hum, = ax_temp.plot([], [], color="#38bdf8", linewidth=2, label="Humedad")
    linea_media, = ax_temp.plot([], [], color=ACCENT_GOLD, linewidth=2, linestyle="--", label="Media de temperatura")
    ax_temp.legend(facecolor="#0d1322", edgecolor=BORDER_COLOR, labelcolor=FG_TEXT)

    canvas_temp = FigureCanvasTkAgg(fig_t, master=grafica_frame)
    widget_temp = canvas_temp.get_tk_widget()
    widget_temp.configure(bg=BG_SPACE, highlightthickness=0)
    widget_temp.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

    while True:
        msg = cola_temp.get()
        # Tipo 1: muestra normal de [tipo, humedad, temperatura, (media opcional)]
        if msg[0] == "1" and len(msg) >= 3:
            humedad = float(msg[1])
            temperatura = float(msg[2])
            eje_x.append(idx)

            # Si el cálculo está configurado en Tierra (o el satélite no envió media), calculamos media móvil de 10 valores
            if media_tierra == 1 or len(msg) < 4:
                limite = limite_slider.get()
                ultimas_temps.append(temperatura)
                if len(ultimas_temps) > 10:
                    ultimas_temps.pop(0)
                media = sum(ultimas_temps) / len(ultimas_temps)
                # Dispara alerta tras 3 lecturas consecutivas por encima del umbral
                cont_medias = (cont_medias + 1) if media > float(limite) else 0
                if cont_medias == 3:
                    enviar_comando([3])
                    registrar_evento("Alerta        Se ha superado el límite de temperatura introducido")
            else:
                media = float(msg[3])

            temperaturas.append(temperatura)
            humedades.append(humedad)
            medias.append(media)
            # Ventana deslizante para mostrar siempre las últimas 100 muestras
            if len(temperaturas) >= 100:
                ax_temp.set_xlim(idx - 100, idx)

            linea_temp.set_data(eje_x, temperaturas)
            linea_hum.set_data(eje_x, humedades)
            linea_media.set_data(eje_x, medias)
            ax_temp.set_title(f"Iteración nº{idx}", color=FG_TEXT)
            ax_temp.relim()
            ax_temp.autoscale_view()
            canvas_temp.draw_idle()
            idx += 1

        # Tipo 3: alertas enviadas por el satélite o por el Arduino de Tierra
        elif msg[0] == "3" and len(msg) >= 2:
            if msg[1] == "1":
                registrar_evento("Alerta        El sensor del satélite no funciona")
                mostrar_alerta_ui("error", "Alerta", "¡El sensor del satélite no funciona!")
            elif msg[1] == "0":
                registrar_evento("Alerta        No se recibe información del satélite")
                mostrar_alerta_ui("warn", "Alerta", "¡No se recibe información del satélite!")
            elif msg[1] == "2":
                registrar_evento("Alerta        Se ha superado el límite de temperatura introducido")
                mostrar_alerta_ui("warn", "Alerta", "Se ha superado el límite de temperatura introducido")


# --- 6. FUNCIONES DE LOS BOTONES (PESTAÑA 1: TEMPERATURA Y HUMEDAD) ---
def iniciar() -> None:
    """Inicia el envío de telemetría desde el satélite y arranca el hilo de la gráfica."""
    global hilo_temp_iniciado
    registrar_evento("Comando       Iniciar medicion de temperatura y humedad")
    enviar_comando([1, 1])
    if not hilo_temp_iniciado:
        hilo_temp_iniciado = True
        threading.Thread(target=recepcion, daemon=True).start()


def pausar() -> None:
    """Pide al satélite detener temporalmente las lecturas de temperatura y humedad."""
    registrar_evento("Comando       Pausar medicion de temperatura y humedad")
    enviar_comando([1, 0])


def reanudar() -> None:
    """Reanuda las lecturas periódicas de temperatura y humedad."""
    registrar_evento("Comando       Reanudar medicion de temperatura y humedad")
    enviar_comando([1, 1])


def modificar_periodo() -> None:
    """Valida el periodo introducido (1-255 s) y lo envía al satélite (comando 5)."""
    periodo = periodo_entry.get().strip()
    if not periodo.isdigit() or not (1 <= int(periodo) <= 255):
        messagebox.showerror(title="Alerta", message="¡Introduce un periodo válido en segundos (entero entre 1 y 255)!")
        return
    registrar_evento(f"Comando       Modificado el periodo de transmision de datos de temperatura y humedad a {periodo} segundos")
    enviar_comando([5, int(periodo)])


def mediasat() -> None:
    """Delega el cálculo de la media y el límite térmico al propio satélite (comando 2)."""
    global media_tierra
    limite = int(limite_slider.get())
    registrar_evento("Comando       Calcular la media de temperatura en el satélite")
    enviar_comando([2, 1, limite])
    media_tierra = 0


def mediatierra() -> None:
    """Indica que la media de temperatura se calculará localmente en el PC (comando 2)."""
    global media_tierra
    registrar_evento("Comando       Calcular la media de temperatura en tierra")
    enviar_comando([2, 0])
    media_tierra = 1


# --- 7. FUNCIONES DE LOS BOTONES (PESTAÑA 3: RADAR ULTRASÓNICO) ---
def mandar_angulo() -> None:
    """Fija manualmente el ángulo del servomotor entre 0° y 180° (comando 4)."""
    raw = insertar_grado.get().strip()
    try:
        valor = int(raw)
        if not (0 <= valor <= 180):
            raise ValueError
    except ValueError:
        messagebox.showerror(title="Alerta", message="¡El valor introducido no es un entero entre 0 y 180!")
        return
    registrar_evento(f"Comando       Modificado el ángulo del sensor de ultrasonidos a {valor}º")
    enviar_comando([4, valor])


def reiniciar_rotacion() -> None:
    """Vuelve a activar el barrido automático del servomotor (valor especial 255)."""
    registrar_evento("Comando       Reiniciada la rotacion del sensor de utrasonidos")
    enviar_comando([4, 255])


def iniciar_hilo_grafico() -> None:
    """Arranca el hilo encargado de dibujar el gráfico polar del radar."""
    global hilo_radar_iniciado
    registrar_evento("Comando       Iniciar la gráfica del radar")
    if not hilo_radar_iniciado:
        hilo_radar_iniciado = True
        threading.Thread(target=plot_angulos, daemon=True).start()


# --- 8. FUNCIONES DE PESTAÑA 2 (OBSERVACIONES Y FILTROS) ---
def introducir_observacion() -> None:
    """Guarda un comentario escrito manualmente por el operador en eventos.txt."""
    registrar_evento("Observacion   " + Observacion.get())


def plot_angulos() -> None:
    """Hilo del radar: dibuja en coordenadas polares las últimas 8 lecturas de ambos sensores."""
    angles, vals1, vals2 = [], [], []
    angulos_guia = [0, 45, 90, 135, 180, 225, 270, 315]
    leyenda = [
        Line2D([0], [0], marker="o", color="none", label="Sensor 1", markerfacecolor="#38bdf8", markeredgecolor="#ffffff", markersize=7),
        Line2D([0], [0], marker="s", color="none", label="Sensor 2", markerfacecolor="#ff971f", markeredgecolor="#ffffff", markersize=6),
        Line2D([0], [0], color="#38bdf8", lw=4, alpha=0.5, label="Área barrida"),
    ]

    while True:
        msg = cola_radar.get()
        if not (msg[0] == "4" and len(msg) >= 4):
            continue

        # Guardamos el ángulo en radianes y las distancias de los dos sensores opuestos
        angles.append(math.radians(float(msg[3])))
        vals1.append(float(msg[1]))
        vals2.append(float(msg[2]))

        # Conservamos solo las últimas 8 posiciones para dar efecto de estela reciente
        if len(angles) > 8:
            angles.pop(0)
            vals1.pop(0)
            vals2.pop(0)

        ax.clear()
        ax.set_facecolor(BG_SPACE)
        max_val = max(max(vals1, default=1.0), max(vals2, default=1.0)) * 1.2
        if max_val <= 0.0:
            max_val = 100.0

        n_pts = len(angles)
        for i in range(n_pts):
            # Sensor 1 apunta al ángulo a1; sensor 2 apunta en dirección opuesta (a1 + pi)
            a1, v1, v2 = angles[i], vals1[i], vals2[i]
            x1, y1 = v1 * math.cos(a1), v1 * math.sin(a1)
            x2, y2 = v2 * math.cos(a1 + math.pi), v2 * math.sin(a1 + math.pi)
            alpha = (i + 1) / n_pts  # Las lecturas más recientes se dibujan más opacas

            # Sombreamos el área barrida entre la lectura anterior y la actual
            if i > 0:
                a0, v1_0, v2_0 = angles[i - 1], vals1[i - 1], vals2[i - 1]
                ax.fill(
                    [v1_0 * math.cos(a0), x1, x2, v2_0 * math.cos(a0 + math.pi)],
                    [v1_0 * math.sin(a0), y1, y2, v2_0 * math.sin(a0 + math.pi)],
                    color="#38bdf8",
                    alpha=alpha * 0.28,
                )

            if i == n_pts - 1:
                ax.plot([x1, x2], [y1, y2], color=ACCENT_GOLD, linewidth=1.8)
            else:
                ax.plot([x1, x2], [y1, y2], color="#4b6584", linewidth=1, alpha=alpha * 0.5)

            ax.plot(x1, y1, marker="o", color="#38bdf8", markeredgecolor="#ffffff", markersize=7, alpha=alpha)
            ax.plot(x2, y2, marker="s", color="#ff971f", markeredgecolor="#ffffff", markersize=6, alpha=alpha)

        ax.set_xlim(-max_val, max_val)
        ax.set_ylim(-max_val, max_val)
        ax.set_aspect("equal")

        # Dibujamos 4 anillos concéntricos de referencia
        for r_circ in np.linspace(max_val / 4, max_val, 4):
            ax.add_patch(Circle((0, 0), r_circ, color="#3a506b", fill=False, linestyle="--", alpha=0.55))

        # Dibujamos los radios guía y sus etiquetas en grados
        dist_lbl = max_val * 1.08
        for deg in angulos_guia:
            rad = math.radians(deg)
            ax.plot([0, max_val * math.cos(rad)], [0, max_val * math.sin(rad)], color="#3a506b", linestyle=":", alpha=0.45)
            ax.text(dist_lbl * math.cos(rad), dist_lbl * math.sin(rad), f"{deg}°", ha="center", va="center", fontsize=9, color=FG_MUTED)

        ax.legend(handles=leyenda, loc="upper right", frameon=True, facecolor="#0d1322", edgecolor=BORDER_COLOR, labelcolor=FG_TEXT)
        ax.axis("off")
        canvas.draw_idle()


def toggle_filtro(tipo: str, boton: tk.Button, color_activo: str) -> None:
    """Alterna el estado encendido/apagado de un botón de filtro y actualiza su color."""
    activo = not filtros_activos[tipo]
    filtros_activos[tipo] = activo
    if activo:
        boton.config(bg="#4b7187", fg="#ffffff")
    else:
        boton.config(bg=BG_TAB_INACTIVE, fg=FG_MUTED)


def buscar() -> None:
    """Recorre eventos.txt y muestra en la consola solo las líneas que cumplen los filtros."""
    eventos_fp.flush()
    eventos_fp.seek(0)  # Volvemos al principio del archivo para leer todo el historial
    consola.config(state="normal")
    consola.delete("1.0", tk.END)

    fecha = texto_fecha.get().strip()
    hora = texto_hora.get().strip()
    tipos = {k for k, v in filtros_activos.items() if v}

    for linea in eventos_fp:
        partes = linea.split(None, 3)
        if len(partes) < 4:
            continue
        ev = Evento(partes[0], partes[1], partes[2], partes[3], linea)
        if tipos and ev.tipo not in tipos:
            continue
        if fecha and ev.fecha != fecha:
            continue
        if hora and ev.hora != hora:
            continue
        consola.insert(tk.END, ev.linea)

    consola.config(state="disabled")


# --- 9. INICIO DE LA APLICACIÓN Y CONSTRUCCIÓN DE LA INTERFAZ ---
# Si no hay Arduino y el usuario decide no continuar, cerramos limpiamente
if not comprobar_conexion_serie():
    try:
        eventos_fp.close()
    except Exception:
        pass
    sys.exit(0)

window = tk.Tk()
window.configure(bg=BG_SPACE)
# Estilos globales por defecto para widgets clásicos de Tkinter
window.option_add("*Background", BG_SPACE)
window.option_add("*Foreground", FG_TEXT)
window.option_add("*LabelFrame.Background", BG_PANEL)
window.option_add("*LabelFrame.Foreground", ACCENT_CYAN)
window.option_add("*Entry.Background", BG_INPUT)
window.option_add("*Entry.Foreground", FG_TEXT)
window.option_add("*Entry.insertBackground", FG_TEXT)
window.option_add("*Text.Background", BG_INPUT)
window.option_add("*Text.Foreground", FG_TEXT)
window.option_add("*Button.relief", "flat")
window.option_add("*Button.borderwidth", 0)
window.option_add("*Button.Foreground", "#ffffff")
tkfont.nametofont("TkDefaultFont").configure(family="Berlin Sans FB", size=10)

font_grande = ("Berlin Sans FB", 20)
font_media = ("Berlin Sans FB", 15)
font_pequena = ("Berlin Sans FB", 10)

# Tema visual personalizado para las pestañas (ttk.Notebook)
style = ttk.Style()
style.theme_use("clam")
style.configure("TNotebook", background=BG_SPACE, bordercolor=BG_SPACE, borderwidth=0)
style.configure("TFrame", background=BG_SPACE, bordercolor=BG_SPACE, borderwidth=0)
style.configure(
    "TNotebook.Tab",
    borderwidth=0,
    background=BG_TAB_INACTIVE,
    foreground=FG_MUTED,
    bordercolor=BG_SPACE,
    padding=(14, 7),
    font=("Berlin Sans FB", 11),
)
style.map(
    "TNotebook.Tab",
    background=[("selected", BG_PANEL), ("active", "#1d2a44")],
    foreground=[("selected", ACCENT_GOLD), ("!selected", FG_MUTED)],
)

estado_conexion = "SIN ARDUINO (Simulación)" if MODO_SIN_ARDUINO else f"Conectado ({SERIAL_DEVICE})"
window.title(f"Estación de Tierra - Control de Satélite [{estado_conexion}]")
window.geometry("1920x1080")
window.rowconfigure(0, weight=1)
window.columnconfigure(0, weight=1)

# Contenedor de pestañas
notebook = ttk.Notebook(window)
notebook.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

tab_temp = ttk.Frame(notebook)
tab_txt = ttk.Frame(notebook)
tab_radar_orbita = ttk.Frame(notebook)
notebook.add(tab_temp, text="Temperatura y humedad")
notebook.add(tab_txt, text="Archivo .txt (Eventos)")
notebook.add(tab_radar_orbita, text="Radar y Órbita 3D")

# Configuramos el reparto proporcional de espacio (weights) en cada pestaña
for frame, rows, cols in (
    (tab_temp, [(0, 10), (1, 2)], [(0, 1), (1, 4)]),
    (tab_txt, [(0, 0), (1, 1), (2, 6)], [(0, 1), (1, 1), (2, 1)]),
    (tab_radar_orbita, [(0, 10), (1, 2)], [(0, 2), (1, 2)]),
):
    for r, w in rows:
        frame.rowconfigure(r, weight=w)
    for c, w in cols:
        frame.columnconfigure(c, weight=w)

lf_opts = dict(bg=BG_PANEL, fg=ACCENT_CYAN, bd=1, relief="solid", highlightbackground=BORDER_COLOR, highlightthickness=1)
entry_opts = dict(bg=BG_INPUT, fg=FG_TEXT, insertbackground=FG_TEXT, relief="flat", highlightbackground=BORDER_COLOR, highlightcolor=ACCENT_CYAN, highlightthickness=1)

# --- PESTAÑA 1: TEMPERATURA Y HUMEDAD ---
controles_frame = tk.LabelFrame(tab_temp, text="Controles", **lf_opts)
controles_frame.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")
for r_idx in range(6):
    controles_frame.rowconfigure(r_idx, weight=1)
controles_frame.columnconfigure(0, weight=1)

for row_i, (txt, bg_c, act_c, cmd) in enumerate([
    ("Iniciar", "#0f9b6e", "#14c38e", iniciar),
    ("Pausar", "#b91c1c", "#dc2626", pausar),
    ("Reanudar", "#0284c7", "#38bdf8", reanudar),
]):
    tk.Button(controles_frame, text=txt, font=font_grande, bg=bg_c, activebackground=act_c, fg="#ffffff", command=cmd).grid(
        row=row_i, column=0, padx=5, pady=5, sticky="nsew"
    )

periodo_entry = tk.Entry(controles_frame, font=font_grande, **entry_opts)
periodo_entry.grid(row=4, column=0, padx=5, pady=5, sticky="nsew")
tk.Button(controles_frame, text="Modificar periodo", font=font_grande, bg="#6d28d9", activebackground="#8b5cf6", fg="#ffffff", command=modificar_periodo).grid(
    row=5, column=0, padx=5, pady=5, sticky="nsew"
)

grafica_frame = tk.LabelFrame(tab_temp, text="Temperatura y humedad", **lf_opts)
grafica_frame.grid(row=0, column=1, padx=5, pady=5, sticky="nsew")
grafica_frame.rowconfigure(0, weight=10)
grafica_frame.columnconfigure(0, weight=1)

media_frame = tk.LabelFrame(tab_temp, text="Cálculo de la media de temperatura", **lf_opts)
media_frame.grid(row=1, column=0, padx=5, pady=5, sticky="nsew")
media_frame.rowconfigure((0, 1), weight=1)
media_frame.columnconfigure(0, weight=1)
tk.Button(media_frame, text="Cálcular desde tierra", font=font_media, bg="#0f766e", activebackground="#14b8a6", fg="#ffffff", command=mediatierra).grid(row=0, column=0, padx=5, pady=5, sticky="nsew")
tk.Button(media_frame, text="Calcular desde el satélite", font=font_media, bg="#4338ca", activebackground="#6366f1", fg="#ffffff", command=mediasat).grid(row=1, column=0, padx=5, pady=5, sticky="nsew")

limite_frame = tk.LabelFrame(tab_temp, text="Temperatura limite (en ºC)", **lf_opts)
limite_frame.grid(row=1, column=1, padx=5, pady=5, sticky="nsew")
limite_frame.rowconfigure(0, weight=1)
limite_frame.columnconfigure(0, weight=1)

# Deslizador para fijar el umbral máximo de temperatura antes de disparar alerta
limite_slider = tk.Scale(
    limite_frame, from_=0, to=100, length=1100, width=30, orient="horizontal",
    tickinterval=25, sliderrelief="sunken", sliderlength=50, highlightthickness=0,
    activebackground=ACCENT_CYAN, bg=BG_PANEL, fg=FG_TEXT, troughcolor=BG_INPUT, font=font_pequena,
)
limite_slider.set(50)
limite_slider.grid(row=0, column=0, pady=(0, 10))

# --- PESTAÑA 2: ARCHIVO .TXT (EVENTOS) ---
obs_frame = tk.LabelFrame(tab_txt, text="Observaciones", **lf_opts)
obs_frame.grid(row=0, column=0, columnspan=3, padx=5, pady=5, sticky="nsew")
obs_frame.rowconfigure(0, weight=2)
obs_frame.rowconfigure(1, weight=1)
obs_frame.columnconfigure(0, weight=1)

Observacion = tk.Entry(obs_frame, font=font_media, **entry_opts)
Observacion.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")
tk.Button(obs_frame, text="Introducir observacion", font=font_media, bg="#0284c7", activebackground="#38bdf8", fg="#ffffff", command=introducir_observacion).grid(row=1, column=0, padx=5, pady=5, sticky="nsew")

filtrar_frame = tk.LabelFrame(tab_txt, text="Filtrar", **lf_opts)
filtrar_frame.grid(row=1, column=0, columnspan=3, padx=5, pady=5, sticky="nsew")
filtrar_frame.rowconfigure(0, weight=1)
filtrar_frame.rowconfigure(1, weight=2)
filtrar_frame.columnconfigure((0, 1, 2), weight=1)

filtro_tipo_frame = tk.LabelFrame(filtrar_frame, text="Filtrar por tipo (seleccionar)", **lf_opts)
filtro_tipo_frame.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")
filtro_tipo_frame.rowconfigure(0, weight=1)
filtro_tipo_frame.columnconfigure((0, 1, 2), weight=1)

boton_alerta = tk.Button(filtro_tipo_frame, text="ALERTAS", font=font_media, bg=BG_TAB_INACTIVE, fg=FG_MUTED, activebackground="#2b4858")
boton_alerta.config(command=lambda: toggle_filtro("Alerta", boton_alerta, "#2b4858"))
boton_alerta.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

boton_comando = tk.Button(filtro_tipo_frame, text="COMANDOS", font=font_media, bg=BG_TAB_INACTIVE, fg=FG_MUTED, activebackground="#2b4858")
boton_comando.config(command=lambda: toggle_filtro("Comando", boton_comando, "#2b4858"))
boton_comando.grid(row=0, column=1, padx=5, pady=5, sticky="nsew")

boton_observacion = tk.Button(filtro_tipo_frame, text="OBSERVACIONES", font=font_media, bg=BG_TAB_INACTIVE, fg=FG_MUTED, activebackground="#2b4858")
boton_observacion.config(command=lambda: toggle_filtro("Observacion", boton_observacion, "#2b4858"))
boton_observacion.grid(row=0, column=2, padx=5, pady=5, sticky="nsew")

filtro_fecha_frame = tk.LabelFrame(filtrar_frame, text="Filtrar por fecha [dd/mm/aaaa]", **lf_opts)
filtro_fecha_frame.grid(row=0, column=1, padx=5, pady=5, sticky="nsew")
filtro_fecha_frame.rowconfigure(0, weight=1)
filtro_fecha_frame.columnconfigure(0, weight=1)
texto_fecha = tk.Entry(filtro_fecha_frame, font=font_media, **entry_opts)
texto_fecha.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

filtro_hora_frame = tk.LabelFrame(filtrar_frame, text="Filtrar por hora [hh:mm]", **lf_opts)
filtro_hora_frame.grid(row=0, column=2, padx=5, pady=5, sticky="nsew")
filtro_hora_frame.rowconfigure(0, weight=1)
filtro_hora_frame.columnconfigure(0, weight=1)
texto_hora = tk.Entry(filtro_hora_frame, font=font_media, **entry_opts)
texto_hora.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

tk.Button(filtrar_frame, text="Filtrar", font=font_media, bg="#0284c7", activebackground="#38bdf8", fg="#ffffff", command=buscar).grid(
    row=1, column=0, columnspan=3, padx=5, pady=5, sticky="nsew"
)

eventos_frame = tk.LabelFrame(tab_txt, text="Busqueda de eventos (eventos.txt)", **lf_opts)
eventos_frame.grid(row=2, column=0, columnspan=3, padx=5, pady=5, sticky="nsew")
eventos_frame.rowconfigure(1, weight=1)
for c_idx in range(6):
    eventos_frame.columnconfigure(c_idx, weight=1)

# Consola de solo lectura para mostrar los resultados filtrados del registro
consola = tk.Text(
    eventos_frame, font=font_media, state="disabled", wrap="none",
    bg=BG_SPACE, fg=FG_TEXT, insertbackground=FG_TEXT,
    relief="flat", highlightbackground=BORDER_COLOR, highlightthickness=1,
)
consola.grid(row=1, column=0, columnspan=6, padx=5, pady=5, sticky="nsew")
scroll_y = tk.Scrollbar(eventos_frame, orient="vertical", command=consola.yview, bg=BG_PANEL, troughcolor=BG_SPACE, activebackground=ACCENT_CYAN)
scroll_y.grid(row=1, column=6, pady=5, sticky="nsw")
consola.config(yscrollcommand=scroll_y.set)

# --- PESTAÑA 3: RADAR Y ÓRBITA 3D ---
radio_frame = tk.LabelFrame(tab_radar_orbita, text="Sensor de distancia", **lf_opts)
radio_frame.grid(row=0, column=0, padx=5, pady=5, sticky="nsew")

controles_radio_frame = tk.LabelFrame(tab_radar_orbita, text="Controles sensor de distancia", **lf_opts)
controles_radio_frame.grid(row=1, column=0, padx=5, pady=5, sticky="nsew")
controles_radio_frame.rowconfigure((0, 1, 2), weight=1)
controles_radio_frame.columnconfigure((0, 1), weight=1)

insertar_grado = tk.Entry(controles_radio_frame, font=font_media, **entry_opts)
insertar_grado.grid(row=0, column=0, columnspan=2, padx=5, pady=5, sticky="nsew")
tk.Button(controles_radio_frame, text="Establecer posicion", font=font_media, bg="#0284c7", activebackground="#38bdf8", fg="#ffffff", command=mandar_angulo).grid(row=1, column=0, padx=5, pady=5, sticky="nsew")
tk.Button(controles_radio_frame, text="Reiniciar rotación", font=font_media, bg="#0f766e", activebackground="#14b8a6", fg="#ffffff", command=reiniciar_rotacion).grid(row=1, column=1, padx=5, pady=5, sticky="nsew")
tk.Button(controles_radio_frame, text="Graficar", font=font_media, bg="#6d28d9", activebackground="#8b5cf6", fg="#ffffff", command=iniciar_hilo_grafico).grid(row=2, column=0, columnspan=2, padx=5, pady=5, sticky="nsew")

posicion_satelite_frame = tk.LabelFrame(tab_radar_orbita, text="Posición del satélite (2D y 3D)", **lf_opts)
posicion_satelite_frame.grid(row=0, column=1, rowspan=2, padx=5, pady=5, sticky="nsew")
posicion_satelite_frame.rowconfigure(0, weight=2)
posicion_satelite_frame.rowconfigure(1, weight=3)
posicion_satelite_frame.columnconfigure(0, weight=1)

# Cargamos la textura del planeta; si no existe a.jpg usamos un fondo gris neutro
try:
    textura = np.asarray(Image.open(TEXTURE_PATH).convert("RGB"), dtype=np.float32) / 255.0
except FileNotFoundError:
    textura = np.ones((50, 50, 3), dtype=np.float32) * 0.5

# Mapa 2D (proyección plana de longitud y latitud)
fig_mapa = Figure(figsize=(4, 2.2), dpi=100, facecolor=BG_SPACE)
ax_mapa = fig_mapa.add_subplot(111, facecolor=BG_PANEL)
ax_mapa.imshow(textura, extent=[-180, 180, -90, 90], aspect="auto", alpha=0.88)
ax_mapa.set_xlim(-180, 180)
ax_mapa.set_ylim(-90, 90)
ax_mapa.set_xticks([-180, -120, -60, 0, 60, 120, 180])
ax_mapa.set_yticks([-90, -45, 0, 45, 90])
ax_mapa.grid(True, color="#7aa2f7", linestyle=":", linewidth=0.6, alpha=0.35)
for spine in ax_mapa.spines.values():
    spine.set_color(BORDER_COLOR)
ax_mapa.tick_params(colors=FG_MUTED, labelsize=7)
ax_mapa.set_xlabel("Longitud (°)", color=FG_MUTED, fontsize=8)
ax_mapa.set_ylabel("Latitud (°)", color=FG_MUTED, fontsize=8)
ax_mapa.set_title("Traza terrestre 2D", fontsize=9, color=FG_TEXT)

linea_mapa_halo, = ax_mapa.plot([], [], color=ACCENT_ORANGE, linewidth=4.5, alpha=0.4, zorder=4)
linea_mapa, = ax_mapa.plot([], [], color=ACCENT_GOLD, linewidth=1.8, alpha=1.0, zorder=5, label="Traza")
punto_mapa_halo = ax_mapa.scatter([], [], color="#ff3b30", s=120, alpha=0.4, edgecolors="none", zorder=6)
punto_mapa = ax_mapa.scatter([], [], color="#ffffff", edgecolors="#ff3b30", linewidths=1.5, s=38, zorder=7, label="Satélite")
ax_mapa.legend(loc="upper right", fontsize=7, facecolor="#0d1322", edgecolor="#334e68", labelcolor=FG_TEXT)
fig_mapa.tight_layout(pad=0.6)

canvas_mapa = FigureCanvasTkAgg(fig_mapa, master=posicion_satelite_frame)
w_mapa = canvas_mapa.get_tk_widget()
w_mapa.configure(bg=BG_SPACE, highlightthickness=0)
w_mapa.grid(row=0, column=0, padx=2, pady=(2, 4), sticky="nsew")
canvas_mapa.draw()

# Globo 3D (esfera terrestre con campo de estrellas decorativo)
fig_esfera = Figure(figsize=(4, 3.6), dpi=100, facecolor=BG_SPACE)
ax_esfera = fig_esfera.add_subplot(111, projection="3d", facecolor=BG_SPACE)
for axis in (ax_esfera.xaxis, ax_esfera.yaxis, ax_esfera.zaxis):
    axis.pane.set_facecolor(BG_SPACE)
    axis.pane.set_edgecolor("#1b263b")
    axis._axinfo["grid"]["color"] = (0.35, 0.50, 0.75, 0.18)

# Coordenadas esféricas paramétricas para envolver la textura en un globo de radio 1
h_tex, w_tex, _ = textura.shape
u = np.linspace(0, 2 * np.pi, w_tex)
v = np.linspace(0, np.pi, h_tex)
x_esf = np.outer(np.cos(u), np.sin(v))
y_esf = np.outer(np.sin(u), np.sin(v))
z_esf = np.outer(np.ones_like(u), np.cos(v))

# Generamos 260 estrellas de fondo con semilla fija (42) para que siempre sean las mismas
rng = np.random.default_rng(42)
n_est = 260
r_est = rng.uniform(2.2, 4.5, n_est)
th_est = rng.uniform(0, 2 * np.pi, n_est)
ph_est = np.arccos(rng.uniform(-1, 1, n_est))
ax_esfera.scatter(
    r_est * np.sin(ph_est) * np.cos(th_est),
    r_est * np.sin(ph_est) * np.sin(th_est),
    r_est * np.cos(ph_est),
    c="#dcebff", s=rng.uniform(2, 14, n_est), alpha=0.75, edgecolors="none", depthshade=False,
)

ax_esfera.plot_surface(
    x_esf, y_esf, z_esf,
    facecolors=np.swapaxes(textura, 0, 1),
    edgecolor="none", alpha=0.94, shade=False, rstride=4, cstride=4, zorder=1,
)

# Anillo ecuatorial de referencia (altitud nominal ~400 km respecto al radio terrestre)
u_ring = np.linspace(0, 2 * np.pi, 180)
ax_esfera.plot(1.063 * np.cos(u_ring), 1.063 * np.sin(u_ring), np.zeros_like(u_ring), color="#7aa2f7", linestyle="--", linewidth=0.9, alpha=0.35, zorder=2)

linea_orbita_halo, = ax_esfera.plot([], [], [], color=ACCENT_ORANGE, linewidth=5.5, alpha=0.35, zorder=9)
linea_orbita, = ax_esfera.plot([], [], [], color=ACCENT_GOLD, linewidth=2.6, alpha=1.0, zorder=10, label="Órbita")
punto_actual_halo = ax_esfera.scatter([], [], [], color="#ff3b30", s=180, alpha=0.35, edgecolors="none", zorder=11, depthshade=False)
punto_actual = ax_esfera.scatter([], [], [], color="#ffffff", edgecolors="#ff3b30", linewidths=2.0, s=65, zorder=12, label="Satélite")

ax_esfera.set_box_aspect([1, 1, 1])
ax_esfera.set_xlim(-1.2, 1.2)
ax_esfera.set_ylim(-1.2, 1.2)
ax_esfera.set_zlim(-1.2, 1.2)
ax_esfera.set_xlabel("X", color=FG_MUTED)
ax_esfera.set_ylabel("Y", color=FG_MUTED)
ax_esfera.set_zlabel("Z", color=FG_MUTED)
ax_esfera.tick_params(colors="#7c93ab", labelsize=8)
ax_esfera.set_title("Satélite (Órbita Esférica 3D)", fontsize=10, color=FG_TEXT)
ax_esfera.legend(loc="upper left", fontsize=8, facecolor="#0d1322", edgecolor="#334e68", labelcolor=FG_TEXT)

canvas_esfera = FigureCanvasTkAgg(fig_esfera, master=posicion_satelite_frame)
w_esfera = canvas_esfera.get_tk_widget()
w_esfera.configure(bg=BG_SPACE, highlightthickness=0)
w_esfera.grid(row=1, column=0, padx=2, pady=(4, 2), sticky="nsew")
canvas_esfera.draw()

# Lienzo inicial del radar (se rellena al pulsar "Graficar")
fig = Figure(figsize=(5, 5), dpi=100, facecolor=BG_SPACE)
ax = fig.add_subplot(111, facecolor=BG_SPACE)
ax.axis("off")
canvas = FigureCanvasTkAgg(fig, master=radio_frame)
w_radar = canvas.get_tk_widget()
w_radar.configure(bg=BG_SPACE, highlightthickness=0)
w_radar.pack(fill=tk.BOTH, expand=True)


def on_destroy(event):
    """Libera el puerto serie y el archivo de eventos al cerrar la ventana principal."""
    if event.widget != window:
        return
    for resource in (mySerial, eventos_fp):
        try:
            if resource is not None and not getattr(resource, "closed", False):
                resource.close()
        except Exception:
            pass
    os._exit(0)


# Registramos el cierre limpio y lanzamos los hilos de fondo justo cuando la UI esté lista
window.bind("<Destroy>", on_destroy)
window.after_idle(lambda: (
    threading.Thread(target=leer_linea, daemon=True).start(),
    window.after(100, actualizar_orbita),
))
window.mainloop()
