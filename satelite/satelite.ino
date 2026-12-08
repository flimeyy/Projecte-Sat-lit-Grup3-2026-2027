// Definiciones necesarias para el sensor de temperatura y humedad DHT11
#include <DHT.h>
#define DHTPIN 2        // Pin digital conectado a la señal de datos del DHT11
#define DHTTYPE DHT11   // Modelo de sensor utilizado
DHT dht(DHTPIN, DHTTYPE);
bool esperandoTimeout = false;    // Indica si se está esperando el tiempo de error del sensor
unsigned long nextTimeoutHT = 0;  // Marca de tiempo de referencia para el timeout del DHT

// Declaraciones para la comunicación serie por software (enlace LoRa)
#include <SoftwareSerial.h>
SoftwareSerial mySerial(10, 11); // RX = pin 10, TX = pin 11
String rxBuffer = "";            // Buffer acumulado para tramas recibidas por mySerial

// LED indicador y temporizadores de control
const int led = 12;              // LED de estado/actividad en el satélite
unsigned long interval = 3000;   // Intervalo entre lecturas de temperatura/humedad (ms)
unsigned long inicio_temp = 0;   // Último instante en que se procesó el ciclo de temperatura
unsigned long heartbeat = 0;     // Último instante en que se envió el latido ("0")

int temperatura = 0;             // 1 = medición de temperatura activa, 0 = pausada

int mediasat = 0;                // 1 = calcula la media en el satélite, 0 = se calcula en Tierra
float temperaturas[10] = {0};    // Ventana deslizante con las últimas 10 temperaturas

int i = 0;                       // Índice circular actual dentro de `temperaturas`

float suma = 0;                  // Suma acumulada de las temperaturas en la ventana
float media = 0;                 // Media calculada de temperatura
int cont_temp = 0;               // Cantidad total de lecturas recibidas (hasta 10 efectivas)
int cont_medias = 0;             // Veces consecutivas en que la media supera `limite`

int limite = 50;                 // Umbral de temperatura límite para disparar alerta ("3:2")

#include <Servo.h>
#include <string.h>
Servo servoMotor;                // Objeto de control del servomotor del radar

bool rotar = true;               // true = barrido automático del servo; false = ángulo fijo
int grado = 0;                   // Ángulo actual del servomotor (0° a 180°)
int ejecutar = 1;                // Habilita o deshabilita la rutina del radar

// Pines de los dos sensores de ultrasonidos
const int trigPin1 = 9;          // Trigger sensor ultrasónico 1
const int echoPin1 = 8;          // Echo sensor ultrasónico 1
const int trigPin2 = 7;          // Trigger sensor ultrasónico 2
const int echoPin2 = 6;          // Echo sensor ultrasónico 2

// Variables de medición y temporización del radar ultrasónico
unsigned long time1 = 0, time2 = 0;          // Duración de pulsos echo en microsegundos
float distance1 = 0, distance2 = 0;        // Distancias calculadas en centímetros
unsigned long ultimo_radar = 0;              // Último instante en que se midió distancia

// Constantes físicas y parámetros de simulación orbital
const double G = 6.67430e-11;                // Constante gravitacional universal (m^3 kg^-1 s^-2)
const double M = 5.97219e24;                 // Masa de la Tierra (kg)
const double R_EARTH = 6371000;              // Radio medio de la Tierra (m)
const double ALTITUDE = 400000;              // Altitud orbital del satélite (m)
const double EARTH_ROTATION_RATE = 7.2921159e-5; // Velocidad angular de rotación terrestre (rad/s)
const unsigned long MILLIS_BETWEEN_UPDATES = 10000; // Periodo de actualización orbital (ms)
const double TIME_COMPRESSION = 90.0;        // Factor de aceleración del tiempo simulado
unsigned long nextUpdate = 0;                // Marca de tiempo para la próxima posición orbital
double real_orbital_period = 0;              // Periodo orbital calculado (s)
double r = 0;                                // Radio orbital total (R_EARTH + ALTITUDE)

unsigned long servo_dellay = 0;              // Último instante en que avanzó el ángulo del servo

char msj[40];                                // Buffer de texto para construir tramas de salida
int checksum = 0;                            // Checksum calculado para la trama actual

// Calcula el checksum de 8 bits sumando los bytes del mensaje y tomando módulo 256
int CalcularChecksum(char msj[]) {
  int suma_chk = 0;
  for (unsigned int idx = 0; idx < strlen(msj); idx++) {
    suma_chk += (uint8_t)msj[idx];
  }
  return suma_chk % 256;
}

// Añade "*XX" con el checksum en hexadecimal y envía la trama por mySerial
void Enviar(char msj[], int chk) {
  char checkmsj[44];
  sprintf(checkmsj, "%s*%02X", msj, chk);
  mySerial.println(checkmsj);
  mySerial.flush();
}

void setup() {
  // Calcula el radio orbital y el periodo kepleriano con los parámetros configurados
  r = R_EARTH + ALTITUDE;
  real_orbital_period = 2 * PI * sqrt(pow(r, 3) / (G * M));

  Serial.begin(9600);    // Puerto serie USB hacia el PC / Monitor Serie
  mySerial.begin(9600);  // Puerto serie hacia el módulo LoRa
  rxBuffer.reserve(64);  // Reserva memoria para evitar fragmentación del String
  dht.begin();           // Inicializa el sensor DHT11

  pinMode(led, OUTPUT);
  digitalWrite(led, LOW);

  // Inicializa todos los temporizadores con el instante actual
  unsigned long ahora = millis();
  nextUpdate = ahora + MILLIS_BETWEEN_UPDATES;
  inicio_temp = ahora;
  heartbeat = ahora;
  ultimo_radar = ahora;
  servo_dellay = ahora;

  // Configura pines de trigger y echo de ambos sensores de ultrasonidos
  pinMode(trigPin1, OUTPUT);
  digitalWrite(trigPin1, LOW);
  pinMode(echoPin1, INPUT);

  pinMode(trigPin2, OUTPUT);
  digitalWrite(trigPin2, LOW);
  pinMode(echoPin2, INPUT);

  // Conecta el servomotor al pin 3 y lo lleva al ángulo inicial
  servoMotor.attach(3);
  servoMotor.write(grado);

  Serial.println("SATELITE LISTO - ESCUCHANDO COMANDOS EN MY SERIAL (10,11)");
}

// Calcula la posición 3D (x, y, z) en órbita, la muestra por USB y la envía por LoRa ("7:x:y:z")
void simulate_orbit(unsigned long ms, double inclination, int ecef) {
  double t_sim = (ms / 1000.0) * TIME_COMPRESSION;
  double angle = 2 * PI * (t_sim / real_orbital_period);
  double x = r * cos(angle);
  double y = r * sin(angle) * cos(inclination);
  double z = r * sin(angle) * sin(inclination);

  // Aplica rotación terrestre opcional para pasar a coordenadas ECEF
  if (ecef) {
    double theta = EARTH_ROTATION_RATE * t_sim;
    double x_ecef = x * cos(theta) - y * sin(theta);
    double y_ecef = x * sin(theta) + y * cos(theta);
    x = x_ecef;
    y = y_ecef;
  }

  Serial.print("Time: ");
  Serial.print(t_sim);
  Serial.print(" s | Position: (X: ");
  Serial.print(x);
  Serial.print(" m, Y: ");
  Serial.print(y);
  Serial.print(" m, Z: ");
  Serial.print(z);
  Serial.println(" m)");

  mySerial.print("7:");
  mySerial.print(x);
  mySerial.print(":");
  mySerial.print(y);
  mySerial.print(":");
  mySerial.println(z);
  mySerial.flush();
}

// Interpreta y ejecuta los comandos recibidos desde Tierra o desde el puerto serie USB
void procesarComando(String comando) {
  comando.trim();
  if (comando.length() == 0) return;

  // Indica visualmente la recepción del comando mediante un breve pulso en el LED
  digitalWrite(led, HIGH);
  delay(10);
  digitalWrite(led, LOW);

  Serial.print("CMD RX SATELITE: [");
  Serial.print(comando);
  Serial.println("]");

  int fin = comando.indexOf(':');
  int codigo = (fin != -1) ? comando.substring(0, fin).toInt() : comando.toInt();

  // Código 1 -> Activar (1:1) o pausar (1:0) medición de temperatura y humedad
  if (codigo == 1 && fin != -1) {
    int sub = comando.substring(fin + 1).toInt();
    temperatura = (sub == 1) ? 1 : 0;
    Serial.print("Estado temperatura -> ");
    Serial.println(temperatura);
  }
  // Código 2 -> Seleccionar cálculo de media en Tierra (2:0) o en Satélite con límite (2:1:limite)
  else if (codigo == 2 && fin != -1) {
    String resto = comando.substring(fin + 1);
    int sep2 = resto.indexOf(':');
    int sub = (sep2 != -1) ? resto.substring(0, sep2).toInt() : resto.toInt();
    if (sub == 0) {
      mediasat = 0;
      Serial.println("Media calculada en TIERRA");
    } else if (sub == 1) {
      mediasat = 1;
      if (sep2 != -1) {
        limite = resto.substring(sep2 + 1).toInt();
      }
      Serial.print("Media en SATELITE activa. Nuevo limite: ");
      Serial.println(limite);
    }
  }
  // Código 4 -> Fijar ángulo del servo (4:grado:...) o reactivar rotación automática (4:-1:...)
  else if (codigo == 4 && fin != -1) {
    String resto = comando.substring(fin + 1);
    int sep2 = resto.indexOf(':');
    int mensaje = (sep2 != -1) ? resto.substring(0, sep2).toInt() : resto.toInt();
    if (mensaje != -1) {
      grado = constrain(mensaje, 0, 180);
      rotar = false;
      servoMotor.write(grado);
      Serial.print("Angulo fijo servo: ");
      Serial.println(grado);
    } else {
      rotar = true;
      Serial.println("Rotacion servo reactivada");
    }
  }
  // Código 5 -> Modificar el periodo de muestreo de temperatura/humedad en segundos (5:seg)
  else if (codigo == 5 && fin != -1) {
    int mensaje = comando.substring(fin + 1).toInt();
    if (mensaje > 0) {
      interval = (unsigned long)mensaje * 1000UL;
      Serial.print("Nuevo periodo (ms): ");
      Serial.println(interval);
    }
  }
}

String usbBuffer = ""; // Buffer acumulado para comandos enviados directamente por Serial (USB)

// Lee líneas completas terminadas en '\n' tanto desde mySerial (LoRa) como desde Serial (USB)
void leerComandosSerie() {
  while (mySerial.available() > 0) {
    char c = (char)mySerial.read();
    if (c == '\n') {
      procesarComando(rxBuffer);
      rxBuffer = "";
    } else if (c != '\r') {
      if (rxBuffer.length() < 63) {
        rxBuffer += c;
      } else {
        rxBuffer = ""; // Descarta trama si supera el tamaño máximo permitido
      }
    }
  }

  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n') {
      procesarComando(usbBuffer);
      usbBuffer = "";
    } else if (c != '\r') {
      if (usbBuffer.length() < 63) {
        usbBuffer += c;
      } else {
        usbBuffer = "";
      }
    }
  }
}

void loop() {
  unsigned long currentTime = millis();

  // Comprueba comandos entrantes antes de ejecutar tareas periódicas
  leerComandosSerie();

  // Actualización periódica de la posición orbital
  if (currentTime - nextUpdate >= MILLIS_BETWEEN_UPDATES) {
    simulate_orbit(currentTime, 0, 0);
    nextUpdate = currentTime;
  }

  leerComandosSerie();

  // Lectura y transmisión de temperatura y humedad cuando está habilitada
  if ((currentTime - inicio_temp >= interval) && (temperatura == 1)) {
    digitalWrite(led, HIGH);
    float h = dht.readHumidity();
    float t = dht.readTemperature();

    if (isnan(h) || isnan(t)) {
      // Si la lectura no es válida, activa el temporizador para notificar error de sensor
      if (!esperandoTimeout) {
        esperandoTimeout = true;
        nextTimeoutHT = currentTime;
      }
    } else {
      esperandoTimeout = false;
      if (mediasat == 1) {
        // Mantiene la suma móvil de las últimas 10 temperaturas en el satélite
        if (cont_temp >= 10) {
          suma -= temperaturas[i];
        }
        temperaturas[i] = t;
        cont_temp++;
        suma += t;

        int denom = (cont_temp < 10) ? cont_temp : 10;
        media = suma / denom;

        // Cuenta medias consecutivas por encima del límite configurado
        if (media > limite) {
          cont_medias++;
        } else {
          cont_medias = 0;
        }

        // Si se supera el límite 3 veces seguidas, envía alerta "3:2"; si no, trama "1:hum:temp:media"
        if (cont_medias == 3) {
          sprintf(msj, "3:2");
          checksum = CalcularChecksum(msj);
          Enviar(msj, checksum);
        } else {
          char sh[10], st[10], smedia[10];
          dtostrf(h, 1, 2, sh);
          dtostrf(t, 1, 2, st);
          dtostrf(media, 1, 2, smedia);
          sprintf(msj, "1:%s:%s:%s", sh, st, smedia);
          checksum = CalcularChecksum(msj);
          Enviar(msj, checksum);
        }

        i++;
        if (i >= 10) i = 0;
      } else {
        // Sin media en satélite, envía humedad y temperatura en trama "1:hum:temp"
        char sh[10], st[10];
        dtostrf(h, 1, 2, sh);
        dtostrf(t, 1, 2, st);
        sprintf(msj, "1:%s:%s", sh, st);
        checksum = CalcularChecksum(msj);
        Enviar(msj, checksum);
      }
    }
    digitalWrite(led, LOW);
    inicio_temp = currentTime;
  }

  leerComandosSerie();

  // Envía alerta "3:1" si el sensor DHT lleva 5 segundos sin devolver lecturas válidas
  if (esperandoTimeout && (currentTime - nextTimeoutHT >= 5000UL)) {
    sprintf(msj, "3:1");
    checksum = CalcularChecksum(msj);
    Enviar(msj, checksum);
    esperandoTimeout = false;
    nextTimeoutHT = currentTime;
  }

  leerComandosSerie();

  // Envía trama de latido ("0") cada 3 segundos para mantener activo el enlace
  if (currentTime - heartbeat >= 3000UL) {
    sprintf(msj, "0");
    checksum = CalcularChecksum(msj);
    Enviar(msj, checksum);
    heartbeat = currentTime;
  }

  leerComandosSerie();

  // Rutina del radar ultrasónico y movimiento del servomotor
  if (ejecutar) {
    if (currentTime - ultimo_radar >= 5000UL) {
      // Dispara y mide distancia en el sensor ultrasónico 1
      digitalWrite(trigPin1, HIGH);
      delayMicroseconds(10);
      digitalWrite(trigPin1, LOW);
      time1 = pulseIn(echoPin1, HIGH, 30000UL);

      // Dispara y mide distancia en el sensor ultrasónico 2
      digitalWrite(trigPin2, HIGH);
      delayMicroseconds(10);
      digitalWrite(trigPin2, LOW);
      time2 = pulseIn(echoPin2, HIGH, 30000UL);

      // Convierte duración de pulso a distancia aproximada en cm (0 si no hay eco)
      distance1 = (time1 > 0) ? (time1 / 59.0f) : 0.0f;
      distance2 = (time2 > 0) ? (time2 / 59.0f) : 0.0f;

      // Formatea distancias y ángulo actual en trama "4:dist1:dist2:grado"
      char sdistance1[10], sdistance2[10], sgrado[10];
      dtostrf(distance1, 1, 2, sdistance1);
      dtostrf(distance2, 1, 2, sdistance2);
      dtostrf(grado, 1, 2, sgrado);
      sprintf(msj, "4:%s:%s:%s", sdistance1, sdistance2, sgrado);
      checksum = CalcularChecksum(msj);
      Enviar(msj, checksum);

      ultimo_radar = currentTime;
    }

    // Avanza el ángulo del servomotor cada 1 segundo si la rotación automática está activa
    if (currentTime - servo_dellay >= 1000UL) {
      if (rotar) {
        grado += 10;
        if (grado > 180) {
          grado = 0;
        }
        servoMotor.write(grado);
      }
      servo_dellay = currentTime;
    }
  }
  leerComandosSerie();
}
