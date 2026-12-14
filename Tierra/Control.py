# FORMATO DE TRAMA (con el Arduino de Tierra, en ambos sentidos): [len][tipo][datos...]
# len = número de bytes que siguen al propio byte len.
# NOTA DE SEGURIDAD: El enlace inalámbrico LoRa entre Tierra y el Satélite opera cifrado
# con AES-256 (bloques de 16 bytes + relleno PKCS#7). El Arduino de Tierra actúa como
# pasarela criptográfica entre el enlace radio cifrado y el puerto serie local USB.

import tkinter as tk
from tkinter import messagebox
import serial, threading, time
import struct  # Para decodificar los enteros de 32 bits de la posición orbital
import matplotlib.pyplot as plt
from matplotlib.figure import Figure
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
import numpy as np
from matplotlib.lines import Line2D
import queue
from datetime import datetime
import os
import re
from PIL import Image  # Necesario para cargar la textura de la esfera 3D (pip install pillow)

# Configuración del puerto serie conectado a la estación de Tierra (corregido write_timeout)
device = "/dev/ttyACM1"
mySerial = serial.Serial(device, 9600, timeout=0.1, write_timeout=0.5)
serial_lock = threading.Lock()  # Sincroniza accesos concurrentes de lectura y escritura serie

media_tierra = 1  # 1 = calcula media en Tierra; 0 = calcula media en el satélite
trozos = []       # Última trama convertida a lista de campos (como texto)

# Estados de los botones de filtro en el visor de eventos
alerta_bool = False
comando_bool = False
observacion_bool = False

R_EARTH = 6371000.0  # Radio terrestre en metros para normalizar coordenadas orbitales a radio 1

# Colas thread-safe para pasar datos desde el hilo lector serie a los gráficos y la interfaz
cola_temp = queue.Queue()    # Tramas de telemetría de temperatura/humedad (1) y alertas (3)
cola_radar = queue.Queue()   # Tramas de sensores ultrasónicos y ángulo del radar (4)
cola_orbita = queue.Queue()  # Coordenadas orbitales (x, y, z) normalizadas

# Historial de puntos de la trayectoria orbital
x_orbita = []
y_orbita = []
z_orbita = []

# Archivo de registro de comandos, alertas y observaciones
eventos = open("/home/ramon/Documentos/UPC/CC/proyecto/Tierra/eventos.txt", "a+", encoding="utf-8")
hilo_temp_iniciado = False  # Controla que el hilo de la gráfica de temperatura se lance una sola vez


# Envía una trama binaria [len][datos...] hacia el Arduino de Tierra de forma segura entre hilos
# (Tierra la cifrará automáticamente en AES-256 antes de transmitirla por LoRa al satélite)
def enviar_comando(datos: list):                                 
    if not datos:                                                  
        return
    with serial_lock:
        try:
            mySerial.write(bytes([len(datos)] + datos))            
            mySerial.flush()
            time.sleep(0.05)
            print("Se está enviando el mensaje (cifrado AES-256 en enlace satélite)")

        except Exception as e:
            print("Error enviando comando por serie:", e)


# Escribe una línea con marca de fecha y hora en el archivo de eventos
def registrar_evento(texto: str):
    dt = datetime.today()
    eventos.write(dt.strftime("%d/%m/%Y   %H:%M   ") + texto + "\n")
    eventos.flush()


# Arranca el hilo de lectura serie y programa la actualización periódica de la órbita 3D
def lectura():
    threadRecepcion = threading.Thread(target=leer_linea, daemon=True)
    threadRecepcion.start()
    window.after(100, actualizar_orbita)


# Hilo en segundo plano que lee tramas binarias del puerto serie (ya descifradas por Tierra)
def leer_linea():
    while True:
        try:
            with serial_lock:
                esperando = mySerial.in_waiting
                if esperando > 0:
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

            print(list(datos))                                             
            tipo = datos[0]                                               

            # Si la trama es posición orbital (tipo 7: x, y, z como int32), la envía a la cola orbital
            if tipo == 7 and len(datos) >= 13:                              
                x_m, y_m, z_m = struct.unpack(">iii", datos[1:13])         
                cola_orbita.put((x_m / R_EARTH, y_m / R_EARTH, z_m / R_EARTH))
                continue

            # Convierte la trama a la lista de campos (texto) que ya usaba el resto del programa
            global trozos
            if tipo == 4 and len(datos) >= 6:                               
                d1 = int.from_bytes(datos[1:3], "big")                      
                d2 = int.from_bytes(datos[3:5], "big")                      
                trozos = ["4", str(d1), str(d2), str(datos[5])]             
            else:
                trozos = [str(v) for v in datos]                            
            if trozos[0] in ("1", "3"):
                cola_temp.put(trozos)
            elif trozos[0] == "4":
                cola_radar.put(trozos)
        except Exception as e:
            print("Error leyendo puerto serie:", e)
            time.sleep(0.05)


# Actualiza en el hilo principal de Tkinter la trayectoria y posición actual sobre la esfera 3D
def actualizar_orbita():
    actualizado = False
    while not cola_orbita.empty():
        xn, yn, zn = cola_orbita.get_nowait()
        x_orbita.append(xn)
        y_orbita.append(yn)
        z_orbita.append(zn)
        actualizado = True

    if actualizado and len(x_orbita) > 0:
        linea_orbita.set_data(x_orbita, y_orbita)
        linea_orbita.set_3d_properties(z_orbita)

        punto_actual._offsets3d = ([x_orbita[-1]], [y_orbita[-1]], [z_orbita[-1]])

        # Ajusta dinámicamente los límites de los ejes si la órbita supera el radio normalizado
        max_coord = max(
            1.2,
            max((abs(v) for v in x_orbita), default=1.0) * 1.1,
            max((abs(v) for v in y_orbita), default=1.0) * 1.1,
            max((abs(v) for v in z_orbita), default=1.0) * 1.1,
        )
        ax_esfera.set_xlim(-max_coord, max_coord)
        ax_esfera.set_ylim(-max_coord, max_coord)
        ax_esfera.set_zlim(-max_coord, max_coord)

        canvas_esfera.draw_idle()

    if window.winfo_exists():
        window.after(100, actualizar_orbita)


# Hilo que procesa datos de temperatura/humedad y alertas, y actualiza la gráfica correspondiente
def recepcion():
    temperaturas = []
    ultimas_temps = []
    humedades = []
    medias = []
    cont_medias = 0  # Contador de medias consecutivas que superan el límite en Tierra
    eje_x = []
    i = 0
    media = 0

    # Crea la figura de matplotlib embebida en el panel de temperatura y humedad
    fig = Figure(figsize=(6, 4))
    ax_temp = fig.add_subplot(111)
    ax_temp.set_xlim(0, 100)
    ax_temp.set_ylim(0, 100)
    linea_temp, = ax_temp.plot([], [], label="Temperatura")
    linea_hum, = ax_temp.plot([], [], label="Humedad")
    linea_media, = ax_temp.plot([], [], label="Media de temperatura")
    ax_temp.legend()

    canvas_temp = FigureCanvasTkAgg(fig, master=grafica_frame)
    grafica_widget = canvas_temp.get_tk_widget()
    grafica_widget.config(width=350, height=350)
    grafica_widget.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

    while True:
        trozos_msg = cola_temp.get()
        if trozos_msg[0] == "1" and len(trozos_msg) >= 3:
            eje_x.append(i)
            temperatura = float(trozos_msg[2])
            humedad = float(trozos_msg[1])

            # Calcula la media en Tierra si está seleccionado o si el satélite no envió media
            if media_tierra == 1 or len(trozos_msg) < 4:
                limite = limite_slider.get()
                ultimas_temps.append(temperatura)
                if len(ultimas_temps) > 10:
                    del ultimas_temps[0]
                media = sum(ultimas_temps) / len(ultimas_temps)
                if media > float(limite):
                    cont_medias += 1
                else:
                    cont_medias = 0
                if cont_medias == 3:
                    enviar_comando([3])                                     
                    registrar_evento("Alerta        Se ha superado el límite de temperatura introducido")
            else:
                media = float(trozos_msg[3])

            temperaturas.append(temperatura)
            humedades.append(humedad)
            medias.append(media)
            if len(temperaturas) >= 100:
                ax_temp.set_xlim(i - 100, i)

            linea_temp.set_data(eje_x, temperaturas)
            linea_hum.set_data(eje_x, humedades)
            linea_media.set_data(eje_x, medias)
            ax_temp.set_title("Iteracion nº{}".format(i))
            ax_temp.relim()
            ax_temp.autoscale_view()
            canvas_temp.draw_idle()

            i += 1

        # Gestiona las alertas recibidas desde el satélite (tipo 3, código de alerta)
        elif trozos_msg[0] == "3" and len(trozos_msg) >= 2:
            if trozos_msg[1] == "1":
                registrar_evento("Alerta        El sensor del satélite no funciona")
                messagebox.showerror(title="Alerta", message="¡El sensor del satélite no funciona!")
            elif trozos_msg[1] == "0":
                registrar_evento("Alerta        No se recibe información del satélite")
                messagebox.showwarning(title="Alerta", message="¡No se recibe información del satélite!")
            elif trozos_msg[1] == "2":
                registrar_evento("Alerta        Se ha superado el límite de temperatura introducido")
                messagebox.showwarning(title="Alerta", message="Se ha superado el límite de temperatura introducido")


# Envía orden de iniciar medición ([1, 1]) y lanza el hilo de recepción de temperatura si aún no existe
def iniciar():
    global hilo_temp_iniciado
    registrar_evento("Comando       Iniciar medicion de temperatura y humedad")
    enviar_comando([1, 1])                                                  
    print("Funciona")
    if not hilo_temp_iniciado:
        hilo_temp_iniciado = True
        threadRecepcion = threading.Thread(target=recepcion, daemon=True)
        threadRecepcion.start()


# Envía orden de pausar medición de temperatura y humedad ([1, 0])
def pausar():
    registrar_evento("Comando       Pausar medicion de temperatura y humedad")
    enviar_comando([1, 0])                                                 
    print("Funciona")


# Envía orden de reanudar medición de temperatura y humedad ([1, 1])
def reanudar():
    registrar_evento("Comando       Reanudar medicion de temperatura y humedad")
    enviar_comando([1, 1])                                                
    print("Funciona")


# Valida el periodo introducido y envía el comando [5, segundos] al satélite
def modificar_periodo():
    periodo = periodo_entry.get().strip()
    if not periodo.isdigit() or int(periodo) <= 0 or int(periodo) > 255:    
        messagebox.showerror(title="Alerta", message="¡Introduce un periodo válido en segundos (entero entre 1 y 255)!")   
        return
    registrar_evento("Comando       Modificado el periodo de transmision de datos de temperatura y humedad a " + periodo + " segundos")
    enviar_comando([5, int(periodo)])                                       
    print("Funciona")


# Activa el cálculo de media en el satélite pasando el límite actual del deslizador ([2, 1, limite])
def mediasat():
    limite = int(limite_slider.get())                                       
    mensaje = [2, 1, limite]                                              
    registrar_evento("Comando       Calcular la media de temperatura en el satélite")
    enviar_comando(mensaje)
    print(mensaje)
    global media_tierra
    media_tierra = 0


# Cambia el cálculo de media a Tierra ([2, 0])
def mediatierra():
    registrar_evento("Comando       Calcular la media de temperatura en tierra")
    enviar_comando([2, 0])                                                  
    global media_tierra
    media_tierra = 1


# Valida el ángulo (0-180°) y envía la posición fija del servomotor ([4, angulo])
def mandar_angulo():
    mensaje = insertar_grado.get().strip()
    try:
        valor = int(mensaje)
        if 0 <= valor <= 180:
            registrar_evento("Comando       Modificado el ángulo del sensor de ultrasonidos a " + mensaje + "º")
            enviar_comando([4, valor])                                   
            print([4, valor])                                               
        else:
            raise ValueError
    except ValueError:
        messagebox.showerror(title="Alerta", message="¡El valor introducido no es un entero entre 0 y 180!")


# Reactiva la rotación continua del servomotor ([4, 255])
def reiniciar_rotacion():
    registrar_evento("Comando       Reiniciada la rotacion del sensor de utrasonidos")
    enviar_comando([4, 255])                                               


# Lanza el hilo encargado de dibujar el gráfico polar/cartesiano del radar ultrasónico
def iniciar_hilo_grafico():
    registrar_evento("Comando       Iniciar la gráfica del radar")
    hilo = threading.Thread(target=plot_angulos, daemon=True)
    hilo.start()


# Registra una observación manual introducida por el usuario
def Introducir_observacion():
    registrar_evento("Observacion   " + Observacion.get())


# Hilo que consume datos del radar ("4", d1, d2, angulo) y dibuja el barrido de los dos sensores
def plot_angulos():
    angle1 = []
    value1 = []
    value2 = []

    while True:
        trozos_rad = cola_radar.get()

        if trozos_rad[0] == "4" and len(trozos_rad) >= 4:
            ang = float(trozos_rad[3]) * np.pi / 180
            angle1.append(ang)
            value1.append(float(trozos_rad[1]))
            value2.append(float(trozos_rad[2]))

            # Conserva únicamente los últimos 8 pasos para el efecto de estela/barrido
            if len(angle1) > 8:
                del angle1[0]
                del value1[0]
                del value2[0]

            ax.clear()

            max_val = max(max(value1, default=1), max(value2, default=1)) * 1.2
            if max_val <= 0:
                max_val = 100.0

            # Dibuja los vectores de ambos sensores y el área rellena entre pasos consecutivos
            for idx in range(len(angle1)):
                a1 = angle1[idx]
                v1 = value1[idx]
                v2 = value2[idx]

                x1_curr = v1 * np.cos(a1)
                y1_curr = v1 * np.sin(a1)
                x2_curr = v2 * np.cos(a1 + np.pi)
                y2_curr = v2 * np.sin(a1 + np.pi)

                alpha_val = (idx + 1) / len(angle1)

                if idx > 0:
                    a1_prev = angle1[idx - 1]
                    v1_prev = value1[idx - 1]
                    v2_prev = value2[idx - 1]

                    x1_prev = v1_prev * np.cos(a1_prev)
                    y1_prev = v1_prev * np.sin(a1_prev)
                    x2_prev = v2_prev * np.cos(a1_prev + np.pi)
                    y2_prev = v2_prev * np.sin(a1_prev + np.pi)

                    x_polygon = [x1_prev, x1_curr, x2_curr, x2_prev]
                    y_polygon = [y1_prev, y1_curr, y2_curr, y2_prev]

                    ax.fill(x_polygon, y_polygon, color='#17becf', alpha=alpha_val * 0.35)

                if idx == len(angle1) - 1:
                    ax.plot([x1_curr, x2_curr], [y1_curr, y2_curr], color='#00ffcc', linewidth=2.5)
                else:
                    ax.plot([x1_curr, x2_curr], [y1_curr, y2_curr], color='gray', linewidth=1, alpha=alpha_val * 0.5)

                ax.plot(x1_curr, y1_curr, marker='o', color='blue', markersize=6, alpha=alpha_val)
                ax.plot(x2_curr, y2_curr, marker='s', color='orange', markersize=5, alpha=alpha_val)

            # Configura círculos concéntricos, ejes angulares y leyenda del radar
            ax.set_xlim(-max_val, max_val)
            ax.set_ylim(-max_val, max_val)
            ax.set_aspect('equal')

            for r_circ in np.linspace(max_val / 4, max_val, 4):
                circle = plt.Circle((0, 0), r_circ, color='gray', fill=False, linestyle='--', alpha=0.25)
                ax.add_patch(circle)

            angulos_guia = [0, 45, 90, 135, 180, 225, 270, 315]
            distancia_etiqueta = max_val * 1.08

            for ang_deg in angulos_guia:
                ang_rad = ang_deg * np.pi / 180
                ax.plot([0, max_val * np.cos(ang_rad)], [0, max_val * np.sin(ang_rad)],
                        color='gray', linestyle=':', alpha=0.25)
                ax.text(distancia_etiqueta * np.cos(ang_rad), distancia_etiqueta * np.sin(ang_rad),
                        f"{ang_deg}°", ha='center', va='center', fontsize=9, color='darkgray')

            leyenda_elementos = [
                Line2D([0], [0], marker='o', color='w', label='Sensor 1', markerfacecolor='blue', markersize=6),
                Line2D([0], [0], marker='s', color='w', label='Sensor 2', markerfacecolor='orange', markersize=5),
                Line2D([0], [0], color='#17becf', lw=4, alpha=0.5, label='Área barrida')
            ]
            ax.legend(handles=leyenda_elementos, loc='upper right', frameon=True)

            ax.axis('off')
            canvas.draw_idle()


# Estructura auxiliar para representar cada registro leído de eventos.txt
class evento:
    def __init__(self, fecha, hora, tipo, descripcion, linea):
        self.fecha = fecha
        self.hora = hora
        self.tipo = tipo
        self.descripcion = descripcion
        self.linea = linea


# Alterna el filtro de eventos de tipo "Alerta"
def filtro_alerta():
    global alerta_bool
    if not alerta_bool:
        alerta_bool = True
        boton_alerta.config(bg="#F7F7F7")
    else:
        alerta_bool = False
        boton_alerta.config(bg="#787272")


# Alterna el filtro de eventos de tipo "Comando"
def filtro_comando():
    global comando_bool
    if not comando_bool:
        comando_bool = True
        boton_comando.config(bg="#F7F7F7")
    else:
        comando_bool = False
        boton_comando.config(bg="#787272")


# Alterna el filtro de eventos de tipo "Observacion"
def filtro_observacion():
    global observacion_bool
    if not observacion_bool:
        observacion_bool = True
        boton_observacion.config(bg="#F7F7F7")
    else:
        observacion_bool = False
        boton_observacion.config(bg="#787272")


# Filtra eventos.txt por tipo, fecha y/o hora y muestra los resultados en la consola inferior
def buscar():
    eventos.flush()
    eventos.seek(0)
    consola.config(state="normal")
    consola.delete("1.0", tk.END)
    fecha = texto_fecha.get().strip()
    hora = texto_hora.get().strip()
    fecha_bool = bool(fecha)
    hora_bool = bool(hora)

    tipos = []
    if alerta_bool:
        tipos.append("Alerta")
    if comando_bool:
        tipos.append("Comando")
    if observacion_bool:
        tipos.append("Observacion")

    lista_eventos = []
    for linea in eventos:
        partes = linea.split(None, 3)
        if len(partes) >= 4:
            lista_eventos.append(evento(partes[0], partes[1], partes[2], partes[3], linea))

    for ev in lista_eventos:
        escribir = True
        if tipos and ev.tipo not in tipos:
            escribir = False
        if fecha_bool and ev.fecha != fecha:
            escribir = False
        if hora_bool and ev.hora != hora:
            escribir = False
        if escribir:
            consola.insert(tk.END, ev.linea)
    consola.config(state="disabled")


# --- Construcción de la ventana principal y cuadrícula de widgets ---
window = tk.Tk()
window.geometry("1920x1080")
window.rowconfigure(0, weight=10)
window.rowconfigure(1, weight=1)

for col in range(6):
    window.columnconfigure(col, weight=1)

# Cuadro de la posición del satélite con Esfera 3D
posicion_satelite_frame = tk.LabelFrame(window, text="Posición del satélite (Enlace AES-256)")
posicion_satelite_frame.grid(row=0, column=5, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

posicion_satelite_frame.rowconfigure(0, weight=1)
posicion_satelite_frame.columnconfigure(0, weight=1)

fig_esfera = Figure(figsize=(4, 4), dpi=100)
ax_esfera = fig_esfera.add_subplot(111, projection='3d')

# Carga la textura de la Tierra si existe; en caso contrario usa un gris uniforme
try:
    img = Image.open('/home/ramon/Documentos/UPC/CC/proyecto/Tierra/a.jpg').convert('RGB')
    textura = np.array(img) / 255.0
except FileNotFoundError:
    textura = np.ones((50, 50, 3)) * 0.5

h_tex, w_tex, _ = textura.shape
u = np.linspace(0, 2 * np.pi, w_tex)
v = np.linspace(0, np.pi, h_tex)

r = 1.0
x_esf = r * np.outer(np.cos(u), np.sin(v))
y_esf = r * np.outer(np.sin(u), np.sin(v))
z_esf = r * np.outer(np.ones_like(u), np.cos(v))

textura_mapeada = np.swapaxes(textura, 0, 1)

ax_esfera.plot_surface(
    x_esf, y_esf, z_esf,
    facecolors=textura_mapeada,
    edgecolor='none',
    alpha=1.0,
    shade=False,
    rstride=5, cstride=5
)

linea_orbita, = ax_esfera.plot([], [], [], color='cyan', linewidth=2, label='Órbita')
punto_actual = ax_esfera.scatter([], [], [], color='red', s=45, label='Satélite')

ax_esfera.set_box_aspect([1, 1, 1])
ax_esfera.set_xlim(-1.2, 1.2)
ax_esfera.set_ylim(-1.2, 1.2)
ax_esfera.set_zlim(-1.2, 1.2)
ax_esfera.set_xlabel('X')
ax_esfera.set_ylabel('Y')
ax_esfera.set_zlabel('Z')
ax_esfera.set_title("Satélite (Órbita Esférica)", fontsize=10)
ax_esfera.legend(loc='upper left', fontsize=8)

canvas_esfera = FigureCanvasTkAgg(fig_esfera, master=posicion_satelite_frame)
canvas_esfera_widget = canvas_esfera.get_tk_widget()
canvas_esfera_widget.grid(row=0, column=0, sticky=tk.N + tk.S + tk.E + tk.W)
canvas_esfera.draw()

# Cuadro de controles de medición y periodo
controles_frame = tk.LabelFrame(window, text='Controles')
controles_frame.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

for r_idx in range(6):
    controles_frame.rowconfigure(index=r_idx, weight=1)
controles_frame.columnconfigure(index=0, weight=1)

boton_iniciar = tk.Button(controles_frame, text="Iniciar", font=("Comic Sans MS", 20), bg="chartreuse4", command=iniciar)
boton_iniciar.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_pausar = tk.Button(controles_frame, text="Pausar", font=("Comic Sans MS", 20), bg="DarkRed", command=pausar)
boton_pausar.grid(row=1, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_reanudar = tk.Button(controles_frame, text="Reanudar", font=("Comic Sans MS", 20), bg="DarkOrchid", command=reanudar)
boton_reanudar.grid(row=2, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

periodo_entry = tk.Entry(controles_frame, font=("Comic Sans MS", 10))
periodo_entry.grid(row=4, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_periodo = tk.Button(controles_frame, text="Modificar periodo", font=("Comic Sans MS", 20), bg="DarkOrchid", command=modificar_periodo)
boton_periodo.grid(row=5, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

# Cuadro contenedor de la gráfica de temperatura y humedad
grafica_frame = tk.LabelFrame(window, text='Temperatura y humedad')
grafica_frame.grid(row=0, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

grafica_frame.rowconfigure(index=0, weight=1)
grafica_frame.columnconfigure(index=0, weight=1)

grafica_canvas = tk.Canvas(grafica_frame, width=200, height=200, bg="white")

# Cuadro de selección de dónde calcular la media de temperatura
media_frame = tk.LabelFrame(window, text='Cálculo de la media de temperatura')
media_frame.grid(row=1, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

media_frame.rowconfigure(index=0, weight=1)
media_frame.columnconfigure(index=0, weight=1)
media_frame.columnconfigure(index=1, weight=1)

boton_mediasat = tk.Button(media_frame, text="Calcular desde\nel satélite", font=("Comic Sans MS", 10), bg="LightSkyBlue2", command=mediasat)
boton_mediasat.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_mediatierra = tk.Button(media_frame, text="Cálcular desde\ntierra", font=("Comic Sans MS", 10), bg="dark sea green", command=mediatierra)
boton_mediatierra.grid(row=0, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

# Cuadro deslizador para ajustar la temperatura límite en °C
limite_frame = tk.LabelFrame(window, text='Temperatura limite (en ºC)')
limite_frame.grid(row=1, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

limite_frame.rowconfigure(index=0, weight=1)
limite_frame.columnconfigure(index=0, weight=1)

limite_slider = tk.Scale(limite_frame, from_=0, to=100, length=450, orient="horizontal", tickinterval=25, font=("Comic Sans MS", 6))
limite_slider.set(50)
limite_slider.grid(row=0, column=0)

# Cuadro de controles del radar / servomotor y visor del radar
controles_radio_frame = tk.LabelFrame(window, text="Controles sensor de distancia")
controles_radio_frame.grid(row=1, column=2, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)
controles_radio_frame.rowconfigure(index=0, weight=1)
controles_radio_frame.rowconfigure(index=1, weight=1)
controles_radio_frame.columnconfigure(index=0, weight=1)
controles_radio_frame.columnconfigure(index=1, weight=1)

boton_mandar = tk.Button(controles_radio_frame, text="Establecer posicion", command=mandar_angulo)
boton_mandar.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

insertar_grado = tk.Entry(controles_radio_frame)
insertar_grado.grid(row=0, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

empezar = tk.Button(controles_radio_frame, text="Graficar", command=iniciar_hilo_grafico)
empezar.grid(row=1, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_reiniciar = tk.Button(controles_radio_frame, text="Reiniciar rotación", command=reiniciar_rotacion)
boton_reiniciar.grid(row=1, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

radio_frame = tk.LabelFrame(window, text="Sensor de distancia")
radio_frame.grid(row=0, column=2, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

# Cuadro para registrar observaciones manuales en el log
Observaciones_frame = tk.LabelFrame(window, text="Observaciones")
Observaciones_frame.rowconfigure(index=0, weight=1)
Observaciones_frame.rowconfigure(index=1, weight=1)
Observaciones_frame.columnconfigure(index=0, weight=1)
Observaciones_frame.grid(row=0, column=3, columnspan=2, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

Observacion = tk.Entry(Observaciones_frame)
Observacion.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

Observacion_boton = tk.Button(Observaciones_frame, text="Introducir observacion", command=Introducir_observacion)
Observacion_boton.grid(row=1, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

# Cuadro de búsqueda, filtrado y visualización del historial de eventos
eventos_frame = tk.LabelFrame(window, text="Busqueda de eventos")
eventos_frame.grid(row=1, column=4, columnspan=2, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)
eventos_frame.rowconfigure(0, weight=1)
eventos_frame.rowconfigure(1, weight=1)
for c_idx in range(6):
    eventos_frame.columnconfigure(c_idx, weight=1)

boton_alerta = tk.Button(eventos_frame, text="ALERTAS", font=("Comic Sans MS", 20), bg="#787272", command=filtro_alerta)
boton_alerta.grid(row=0, column=0, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_comando = tk.Button(eventos_frame, text="COMANDOS", font=("Comic Sans MS", 20), bg="#787272", command=filtro_comando)
boton_comando.grid(row=0, column=1, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_observacion = tk.Button(eventos_frame, text="OBSERVACIONES", font=("Comic Sans MS", 20), bg="#787272", command=filtro_observacion)
boton_observacion.grid(row=0, column=2, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

texto_fecha = tk.Entry(eventos_frame, font=("Comic Sans MS", 10))
texto_fecha.grid(row=0, column=3, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

texto_hora = tk.Entry(eventos_frame, font=("Comic Sans MS", 10))
texto_hora.grid(row=0, column=4, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

boton_buscar = tk.Button(eventos_frame, text="Filtrar", font=("Comic Sans MS", 20), bg="#787272", command=buscar)
boton_buscar.grid(row=0, column=5, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

consola = tk.Text(eventos_frame, font=("Comic Sans MS", 13), state="disabled", wrap="none")
consola.grid(row=1, column=0, columnspan=5, padx=5, pady=5, sticky=tk.N + tk.S + tk.E + tk.W)

scroll_y = tk.Scrollbar(eventos_frame, orient="vertical", command=consola.yview)
scroll_y.grid(row=1, column=5, pady=5, sticky=tk.N + tk.S + tk.W)

consola.config(yscrollcommand=scroll_y.set)

# Figura de matplotlib para la representación gráfica del radar
fig = Figure(figsize=(5, 5), dpi=100)
ax = fig.add_subplot(111)
ax.axis('off')

canvas = FigureCanvasTkAgg(fig, master=radio_frame)
canvas_widget = canvas.get_tk_widget()
canvas_widget.pack(fill=tk.BOTH, expand=True)


# Cierra el archivo de eventos y fuerza la salida limpia de todos los hilos al cerrar la ventana
def on_destroy(event):
    if event.widget != window:
        return
    eventos.close()
    os._exit(0)


window.bind("<Destroy>", on_destroy)

window.after_idle(lectura)
window.mainloop()
