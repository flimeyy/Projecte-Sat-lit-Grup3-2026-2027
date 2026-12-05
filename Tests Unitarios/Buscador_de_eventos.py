from datetime import datetime
import tkinter as tk

global alerta_bool
global comando_bool
global observacion_bool
alerta_bool = False
comando_bool = False
observacion_bool = False


class evento ():
    def __init__(self, fecha, hora, tipo, descripcion, linea):
        self.fecha = fecha
        self.hora = hora
        self.tipo = tipo
        self.descripcion = descripcion
        self.linea = linea

def filtro_alerta():
    global alerta_bool
    if not alerta_bool:
        alerta_bool = True
        boton_alerta.config(bg="#F7F7F7")
    else:
        alerta_bool = False
        boton_alerta.config(bg="#787272")

def filtro_comando():
    global comando_bool
    if not comando_bool:
        comando_bool = True
        boton_comando.config(bg="#F7F7F7")
    else:
        comando_bool = False
        boton_comando.config(bg="#787272")
def filtro_observacion():
    global observacion_bool
    if not observacion_bool:
        observacion_bool = True
        boton_observacion.config(bg="#F7F7F7")
    else:
        observacion_bool = False
        boton_observacion.config(bg="#787272")

def buscar():
    eventos.seek(0)
    consola.config(state="normal")
    consola.delete("1.0", tk.END)
    fecha = texto_fecha.get()
    hora = texto_hora.get()
    if fecha:
        fecha_bool = True
    else:
        fecha_bool = False
    if hora:
        hora_bool = True
    else:
        hora_bool = False
    tipos = []
    if alerta_bool:
        tipos.append("Alerta")
    if comando_bool:
        tipos.append("Comando")
    if observacion_bool:
        tipos.append("Observacion")
    lista_eventos = []
    linea = eventos.readline()
    trozos = linea.split(None, 3)
    while linea:
        evento1 = evento(trozos[0], trozos[1], trozos[2], trozos[3], linea)
        lista_eventos.append(evento1)
        linea = eventos.readline()
        trozos = linea.split(None, 3)
    for i in lista_eventos:
        escribir = True
        if tipos and i.tipo not in tipos:
            escribir = False
        if fecha_bool and i.fecha != fecha:
            escribir = False
        if hora_bool and i.hora != hora:
            escribir = False
        if not comando_bool and not alerta_bool and not observacion_bool and not fecha_bool and not hora_bool:
            escribir = True
        if escribir:    
           consola.insert(tk.END, i.linea)
    consola.config(state="disabled")     


eventos = open("eventos.txt", "r+")


window = tk.Tk()
window.geometry("1200x600")
window.rowconfigure(0, weight=1)
window.rowconfigure(1, weight=10)
window.columnconfigure(0, weight=1)
window.columnconfigure(1, weight=1)
window.columnconfigure(2, weight=1)
window.columnconfigure(3, weight=1)
window.columnconfigure(4, weight=1)
window.columnconfigure(5, weight=1)


boton_alerta = tk.Button(window, text="ALERTAS", font=("Comic Sans MS", 20), bg="#787272", command=filtro_alerta)
boton_alerta.grid(row=0,column=0,padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

boton_comando = tk.Button(window, text="COMANDOS", font=("Comic Sans MS", 20), bg="#787272", command=filtro_comando)
boton_comando.grid(row=0,column=1,padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

boton_observacion = tk.Button(window, text="OBSERVACIONES", font=("Comic Sans MS", 20), bg="#787272", command=filtro_observacion)
boton_observacion.grid(row=0,column=2,padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

texto_fecha=tk.Entry(window, font=("Comic Sans MS", 10))
texto_fecha.grid(row=0, column=3, padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

texto_hora=tk.Entry(window, font=("Comic Sans MS", 10))
texto_hora.grid(row=0, column=4, padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

boton_buscar = tk.Button(window, text="Filtrar", font=("Comic Sans MS", 20), bg="#787272", command=buscar)
boton_buscar.grid(row=0,column=5,padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)


consola = tk.Text(window, font=("Comic Sans MS", 10), state="disabled", wrap="none")
consola.grid(row=1, column=0, columnspan=5, padx=5, pady=5, sticky=tk.N+tk.S+tk.E+tk.W)

scroll_y = tk.Scrollbar(window, orient="vertical", command=consola.yview)
scroll_y.grid(row=1, column=5, pady=5, sticky=tk.N+tk.S+tk.W)

consola.config(yscrollcommand=scroll_y.set)

window.mainloop()

eventos.close()