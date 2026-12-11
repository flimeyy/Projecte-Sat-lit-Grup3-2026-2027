# Proyecto Ingeniería de Satélites: Grupo 3 (EETAC)
### Descripción breve del circuito y código (Versión base, 1):
En este proyecto se usan dos placas arduino para simular la comunicación de antena a satélite. El satélite envia datos sobre la humedad y temperatura hacia la tierra, donde se procesarán e insertarán en una gráfica dentro de una interfaz gráfica de Python.
El programa de Python, además de mostrar los datos recibidos, permite mandar comandos hacia el satélite para empezar, pausar y reanudar la recepción de datos.

En el caso de que el satélite no pueda recibir datos de temperatura y humedad a través del sensor DHT, la placa Tierra recibirá un mensaje del satélite donde se explica que no se reciben los datos del sensor.
Por otra parte, si la tierra dejara de recibir datos del satélite al pasar 5 segundos, también se recibiría un mensaje de alerta diferente. En ambos casos, se encendería el LED rojo, que indica que hay un error.

Otros elementos del circuito incluyen el LED verde del satélite (que indica que se están transmitiendo datos) y el LED azul de la tierra (que indica que se están recibiendo datos del satélite).

---
### Video explicativo
[<img width="915" height="515" alt="image" src="https://github.com/user-attachments/assets/c6c2b8e7-7d95-4c13-8fca-78c5ca840153" />](https://drive.google.com/file/d/1ykUhEqpNUyoC-kpXGAwzGxvVKVvOCLyA/view?usp=sharing)
---
*Uso de la inteligencia artificial: Nuestro grupo se ha dispuesto a evitar el uso de la IA en lo máximo posible, limitándonos a busquedas excepcionales de ayuda que no se puedan resolver en la documentación oficial del lenguaje de programación. Hasta la fecha (06-11-2026), no se ha hecho ninguna consulta a dichas herramientas.*

---

### Versión 2:
La 2ª versión de nuestro proyecto ha requerido cambios significativos. Desde la incorporación de un sensor de distancia y rotación hasta una nueva estructuración de envio de datos para planificar la posterior incorporación del sistema LoRa (telecomunicaciones). Todos los cambios aplicados se resumen en la siguiente lista:

#### 1. Protocolo de aplicación:
Debido a que las nuevas adiciones al satélite requieren nuevos tipos de mensajes, los cuales la aplicación de Python tendrá que saber diferenciar. Para poder diferenciar cada mensaje, hemos añadido un caracter identificativo a cada mensaje que varia en función del objetivo de dicho mensaje. En nuestro caso, hemos seguido el siguiente protocolo.

  1. Mensajes enviados por el satélite:

     + __Datos de temperatura y humedad (1):__ Los mensajes que comiencen por el carácter '1' seran los que lleven la información captada por el sensor DHT del satélite. Estos mensajes seguirán la siguiente estructura: __*"1:[dato de humedad(%)]:[dato de temperatura(ºC)]"*__. En caso de que este configurado para que las medias de temperatura se calculen desde el satélite, el mensaje se enviará de la siguiente forma: __*"1:[dato de humedad(%)]:[dato de temperatura(ºC)]:[dato de media de temperaturas(ºC)]"*__. Python se encargará de separar el mensaje y asignar cada dato a us respectiva variable.

      + __Alertas (3):__ Los mensajes que empiecen con un '3' seran aquellos que le indiquen a Pyhton que estan habiendo problemas, ya sean o de comunicación o de temperatura. Estos mensajes los recibirá Python con la siguiente estructura: __"*3:[indicador de tipo de alerta (0/1/2)]"*__.<br/>
En caso de haber un problema de comunicación con el satélite, la estación de tierra enviará el mensaje: *"3:0"*.<br/>
Si hay algun problema con el sensor DHT de temperatura y humedad, el mensaje será: *"3:1"*.<br/>
Por último, si se detecta que la media ha superado el límite de temperatura préviamente introducido por el usuario, la alerta se enviará de esta forma: *"3:2"*.<br/>

      + __Sensor de distancia (4):__ Los mensajes que tengan como primer carácter '4' indicaran información en relación al sensor de distancia. El satélite enviará los datos de los sensores de ultrasonidos de la siguiente forma: __*"4:[distancia captada (sensor1)]:[distancia captada (sensor2)]:[rotación actual]"*__.
    
      + __Posición del satélite (7):__ Los mensajes que tengan como primer carácter '4' indicaran la posición del satélite para graficar la órbita. Estos mensajes seguirán la siguiente forma: __*"7:[posición en el eje x]:[posición en el eje y]:[posición en el eje z]"*__.
    
  2. Mensajes enviados desde la interfaz de python:

      + __Comándos del sensor de temperatura y humedad (1):__ Los mensajes que comiencen por el carácter '1' dan la orden de iniciar (1) parar (2) o reanudar (1) la transmisión de datos de temperatura y humedad. Estos mensajes seguirán la siguiente estructura: __*"1:[Comando]*"__.
    
      + __Cálculo de media (2):__ Los mensajes que comiencen por el carácter '2' deciden donde se calcula la media de temperatura, en tierra (0) o en el satélite (1). Estos mensajes seguirán la siguiente estructura: __*"2:[Comando]*"__.
    
      + __Alerta (3):__ En caso de que las medias de temperatura se calculen en el python y se supere la media establecida, el código de python enviará al arduino tierra el mensaje __*"3*"__ para encender el led de error. Este mensaje no llegará al arduino satélite.
    
      + __Comandos de los sensores de ultrasonidos (4):__ Los mensajes que empiecen por el carácter '4' dan una orden relacionada con la rotación de los sensores de ultrasonidos. Estos mensajes seguirán la siguiente estructura: __*"4:[valor]:0*"__. El valor es un número entero entre 0 y 180 o -1. Si está entre 0 y 180, el servomotor establecerá la rotacón al ángulo dado. Si el valor es -1, el servomotor volverá a rotar con normalidad.

      + __Periodio de transmisión (5):__ El mensaje que tenga como primer carácter el '5' será el que modifique el periodo de transmisión. El mensaje se enviará desde Python al satélite con la siguiente estuctura __*"5:[valor de periodo de transmmisión introducido por el usuario]"*__.


#### 2. Cálculo de medias de temperatura y límite:
Con esta nueva incorporación, seremos capaces de ver la media de los últimos 10 valores de temperatura captados por el sensor DHT. Ahora, la gráfica no solo dibuja la variación de humedad y temperatura, sinó que también la media de esta última. Además, también hemos implementado un sistema que activa una alerta si detecta que los tres últimos datos de la media superan un cierto límite introducido por el usuario a través de un nuevo 'slider' en la interfaz.<br/>
No obstante, el cálculo y la comunicación de la media requiere su propio proceso, el cual puede alterar el funcionamiento del sistema entero dependiendo de donde se realice el cálculo de la media. Debido a esto, le damos la libertad al usuario de poder elegir dónde se realizará este proceso en función de sus intereses a través de dos nuevos botones en la interfaz gráfica.<br/>
Por una parte, calcularlo en el satélite otorga mayor agilidad para activar la alerta en caso de que la temperatura media sobrepase el límite. Por otra parte, si el usuario decide calcularla en Python ahorra un gasto de energía en el satélite que es mas permisible en tierra.

#### 3. Sensor de distancia:
Usando sensores ultrasónicos HC-SR04, hemos incorporado un sistema que detecte objetos cercanos al satélite.<br/>
No obstate, el sensor ultrasónico tiene un rango fijo de 180º, el cual no nos permite detectar objetos que no esten en dicho rango. Para solucionar esto, hemos implementado otro sensor ultrasónico en sentido contrario, ademas de asir ambos a un servo motor. Con estas implementaciones, el satélite es capaz de detectar objetos próximos en un mayor rango.
Seremos capaces de ver estos objetos a través de una nueva gráfica que nos indica la distancia y la posicion a la que se encuentran respecto al sensor.<br/>
Además, el usuario tiene la libertad de introducir el grado de rotación al que quiera que gire el sensor. También tiene la opción de reiniciar la rotación del satélite is asi lo desea.

#### 4. Modificación de periodos de transmisión:
Por último, en esta versión del proyecto también hemos añadido una función que permite al usaurio modificar el periodo de transmisión de datos, modificando el intervalo en el que préviamente trabajaba el código del satélite y sustituyendolo por el nuevo valor introducido por el usuario.

#### 5. Demostración de la versión 2
[<img width="915" height="515" alt="image" src="https://github.com/user-attachments/assets/c6c2b8e7-7d95-4c13-8fca-78c5ca840153" />](https://drive.google.com/file/d/1risGANly8rFAdRtCfwT3UFhoMLZaDDVb/view?usp=sharing)

---

### Versión 3:
Para la 3ª versión del proyecto hemos añadido 4 funcionalidades principales: comunicación inalámbrica, detección de errores en la comunicación, una gráfica 3D de la órbita simulada por el satélite y la capacidad de almacenar y buscar diferentes eventos.

#### 1. Comunicación inalámbrica:
Utilizamos el transmisor/receptor LoRa para la comunicación entre el Arduino satélite y el Arduino tierra sustituyendo la comunicación por cable. Con este cambio, aunque le añadimos latencia a la comunicación entre los Arduinos, podemos alejarlos más. Esto nos permite alejar los Arduinos varios km sin que se corte la comunicación. <br/>
A causa del uso de la comunicación inalámbrica, aparece un problema nuevo de posible pérdida de paquetes. Para solventar este problema, hemos tenido que implementar la siguiente medida.

#### 2. Detección de errores en la comunicación:
Para solventar la pérdida de paquetes por la comunicación inalámbrica, hemos introducido una checksum. Ahora, cuando se envía un mensaje entre los Arduinos, al final del mensaje hay un asterisco seguido de dos caracteres los cuales dependen de todos los caracteres del mensaje. De esta manera, cuando el otro Arduino recibe el mensaje hace la misma operación y si los caracteres de la checksum no cuadran ignora el mensaje evitando así información corrupta.

#### 3. Gráfica 3D de la órbita:
El Arduino satélite cada segundo hace una simulación de una órbita alrededor de la tierra y extrae las coordenadas (x,y,z) para enviárselas al código de python el cual las utiliza para graficar la órbita, marcando tanto el punto actual del satélite como la trayectoria recorrida hasta el momento. <br/>
Actualmente, esta funcionalidad no está acabada y será en la versión siguiente en la que la acabemos.

#### 4. Almacenaje y búsqueda de eventos:
Finalmente, también hemos modificado el código existente para que cada vez que el usuario de algún comando al satélite o se produzca alguna alerta, estos se almacenen en un archivo de texto. Además, el usuario también puede añadir observaciones a través de la interfaz gráfica.<br/>
Hay 3 posibles eventos que se almacenan: comandos dados por el usuario (como iniciar o detener el envío de datos de temperatura y humedad), alertas producidas (como la pérdida de comunicación con el satélite) o observaciones introducidas por el usuario.<br/>
Estos eventos se almacenan con el siguiente formato: 

    dd/mm/aaaa hh:mm [tipo de evento] [descripción del evento]
Finalmente, hemos añadido un buscador con el que se pueden ver todos los eventos y filtrar por tipo, fecha o hora.

#### 5. Video explicativo: Versión 3
[<img width="915" height="515" alt="image" src="https://github.com/user-attachments/assets/c75fec9e-deb5-4a30-ae24-640134d519a3"/>](https://drive.google.com/file/d/1MCihxp6k1HGm1fGciC75r7_PloGUvklb/view?usp=sharing)

---
*Uso de la inteligencia artificial: Nuestro grupo sigue dispuesto a evitar el uso de la IA en lo máximo posible, limitándonos a busquedas excepcionales de ayuda que no se puedan resolver en la documentación oficial del lenguaje de programación. Hasta la fecha (06-12-2026), se ha realizado una búsqueda a través de estas herramientas).*
