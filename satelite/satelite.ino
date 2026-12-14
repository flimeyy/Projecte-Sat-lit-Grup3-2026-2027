// FORMATO DE TRAMA EN AIRE (LoRa, ambos sentidos): [16][16 bytes cifrados AES-256]
// Contenido interno antes de cifrar:
//   Tierra -> Satélite: [tipo][datos...][padding PKCS#7 hasta 16B]
//   Satélite -> Tierra: [tipo][datos...][checksum][padding PKCS#7 hasta 16B]

// Librerías criptográficas para AES-256 (instalar "Crypto" de Rhys Weatherley)
#include <Crypto.h>
#include <AES.h>

// Clave simétrica compartida de 256 bits (32 bytes) - DEBE SER IDÉNTICA EN TIERRA
const uint8_t AES_KEY[32] = {
  0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
  0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
  0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
  0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4
};
AES256 aes256; // Objeto cifrador/descifrador AES-256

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
uint8_t rxBuffer[32];            // Buffer ampliado para admitir tramas cifradas de 16 bytes + len
uint8_t rxIdx = 0;               // Bytes acumulados en rxBuffer
unsigned long rxUltimo = 0;      // Instante del último byte recibido (para resincronizar)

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

uint8_t msj[16];                            
int checksum = 0;                            // Checksum calculado para la trama actual

// Calcula el checksum de 8 bits sumando los bytes del mensaje y tomando módulo 256
int CalcularChecksum(uint8_t msj[], uint8_t n) {     
  int suma_chk = 0;
  for (unsigned int idx = 0; idx < n; idx++) {      
    suma_chk += msj[idx];                         
  }
  return suma_chk % 256;
}

// Aplica relleno PKCS#7 hasta 16 bytes, cifra con AES-256 y envía [16][bloque_cifrado]
void Enviar(uint8_t msj[], uint8_t n, int chk) {
  if (n > 14) return; // Máximo 14 bytes útiles + 1 byte checksum + >=1 byte padding = 16 bytes

  uint8_t bloquePlano[16];
  uint8_t bloqueCifrado[16];

  // Copia los datos útiles y añade el byte de checksum al final
  memcpy(bloquePlano, msj, n);
  bloquePlano[n] = (uint8_t)chk;

  // Relleno PKCS#7: completa hasta 16 bytes con el valor del número de bytes añadidos
  uint8_t longitudReal = n + 1;
  uint8_t pad = 16 - longitudReal;
  for (uint8_t k = longitudReal; k < 16; k++) {
    bloquePlano[k] = pad;
  }

  // Cifra el bloque de 16 bytes con la clave AES-256 configurada
  aes256.encryptBlock(bloqueCifrado, bloquePlano);

  // Transmite la longitud fija cifrada (16) seguida del bloque cifrado por LoRa
  mySerial.write((uint8_t)16);
  mySerial.write(bloqueCifrado, 16);
  mySerial.flush();
}

void setup() {
  // Inicializa el motor criptográfico con la clave de 256 bits
  aes256.setKey(AES_KEY, sizeof(AES_KEY));

  // Calcula el radio orbital y el periodo kepleriano con los parámetros configurados
  r = R_EARTH + ALTITUDE;
  real_orbital_period = 2 * PI * sqrt(pow(r, 3) / (G * M));

  Serial.begin(9600);    // Puerto serie USB hacia el PC / Monitor Serie
  mySerial.begin(9600);  // Puerto serie hacia el módulo LoRa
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

  Serial.println("SATELITE LISTO (AES-256 ACTIVO) - ESCUCHANDO COMANDOS EN MY SERIAL (10,11)");
}

// Calcula la posición 3D (x, y, z) en órbita, la muestra por USB y la envía cifrada por LoRa (tipo 7)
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

  long v[3] = {(long)x, (long)y, (long)z};                 
  msj[0] = 7;                                              
  for (int k = 0; k < 3; k++) {                            
    for (int b = 0; b < 4; b++) {                          
      msj[1 + 4 * k + b] = (v[k] >> (24 - 8 * b)) & 0xFF;  
    }
  }
  checksum = CalcularChecksum(msj, 13);                    
  Enviar(msj, 13, checksum);                              
}

// Interpreta y ejecuta los comandos recibidos desde Tierra o desde el puerto serie USB
void procesarComando(uint8_t *c, uint8_t n) {
  if (n == 0) return;                          

  // Indica visualmente la recepción del comando mediante un breve pulso en el LED
  digitalWrite(led, HIGH);
  delay(10);
  digitalWrite(led, LOW);

  Serial.print("CMD RX SATELITE: tipo=");      
  Serial.println(c[0]);                        

  int codigo = c[0];                         
  int fin = (n > 1) ? 1 : -1;                 

  // Código 1 -> Activar (1:1) o pausar (1:0) medición de temperatura y humedad
  if (codigo == 1 && fin != -1) {
    int sub = c[1];                            
    temperatura = (sub == 1) ? 1 : 0;
    Serial.print("Estado temperatura -> ");
    Serial.println(temperatura);
  }
  // Código 2 -> Seleccionar cálculo de media en Tierra (2:0) o en Satélite con límite (2:1:limite)
  else if (codigo == 2 && fin != -1) {
    int sub = c[1];                            
    if (sub == 0) {
      mediasat = 0;
      Serial.println("Media calculada en TIERRA");
    } else if (sub == 1) {
      mediasat = 1;
      if (n > 2) {                             
        limite = c[2];                         
      }
      Serial.print("Media en SATELITE activa. Nuevo limite: ");
      Serial.println(limite);
    }
  }
  // Código 4 -> Fijar ángulo del servo (4:grado) o reactivar rotación automática (4:255)
  else if (codigo == 4 && fin != -1) {
    int mensaje = c[1];                       
    if (mensaje != 255) {                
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
  // Código 5 -> Modificar el periodo de muestreo de temperatura/humedad en segundos (5:seg, máx 255)
  else if (codigo == 5 && fin != -1) {
    int mensaje = c[1];                        
    if (mensaje > 0) {
      interval = (unsigned long)mensaje * 1000UL;
      Serial.print("Nuevo periodo (ms): ");
      Serial.println(interval);
    }
  }
}

uint8_t usbBuffer[32];      
uint8_t usbIdx = 0;           
unsigned long usbUltimo = 0;  

// Lee tramas del puerto indicado; si cifrado == true, descifra AES-256 y elimina relleno PKCS#7
void leerPuerto(Stream &s, uint8_t *buf, uint8_t &idx, unsigned long &ultimo, bool cifrado) {
  while (s.available() > 0) {
    unsigned long ahora = millis();
    if (idx > 0 && ahora - ultimo > 200UL) idx = 0;   // Trama cortada: resincroniza
    ultimo = ahora;
    buf[idx++] = (uint8_t)s.read();
    if (idx == 1 && buf[0] > 16) {
      idx = 0;                                        // Longitud imposible: descarta
    } else if (idx > buf[0]) {
      uint8_t len = buf[0];
      idx = 0;

      if (cifrado) {
        // Las tramas cifradas por LoRa siempre miden exactamente 16 bytes
        if (len != 16) return;

        uint8_t plano[16];
        aes256.decryptBlock(plano, &buf[1]);

        // Valida y retira el relleno PKCS#7
        uint8_t pad = plano[15];
        if (pad == 0 || pad > 16) return; // Clave incorrecta o trama corrupta
        for (uint8_t k = 16 - pad; k < 16; k++) {
          if (plano[k] != pad) return;    // Integridad de padding fallida
        }

        uint8_t lenReal = 16 - pad;
        procesarComando(plano, lenReal);
      } else {
        // Puerto USB local (depuración en claro)
        procesarComando(&buf[1], len);
      }
    }
  }
}

// Lee tramas binarias tanto desde mySerial (LoRa cifrado) como desde Serial (USB en claro)
void leerComandosSerie() {
  leerPuerto(mySerial, rxBuffer, rxIdx, rxUltimo, true);    
  leerPuerto(Serial, usbBuffer, usbIdx, usbUltimo, false);  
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

        // Si se supera el límite 3 veces seguidas, envía alerta {3,2}; si no, trama {1,hum,temp,media}
        if (cont_medias == 3) {
          msj[0] = 3; msj[1] = 2;                        
          checksum = CalcularChecksum(msj, 2);        
          Enviar(msj, 2, checksum);              
        } else {
          msj[0] = 1;                               
          msj[1] = (uint8_t)h;                             
          msj[2] = (uint8_t)t;                             
          msj[3] = (uint8_t)media;                         
          checksum = CalcularChecksum(msj, 4);             
          Enviar(msj, 4, checksum);                        
        }

        i++;
        if (i >= 10) i = 0;
      } else {
        // Sin media en satélite, envía humedad y temperatura en trama {1,hum,temp}
        msj[0] = 1;                                        
        msj[1] = (uint8_t)h;                               
        msj[2] = (uint8_t)t;                               
        checksum = CalcularChecksum(msj, 3);               
        Enviar(msj, 3, checksum);                          
      }
    }
    digitalWrite(led, LOW);
    inicio_temp = currentTime;
  }

  leerComandosSerie();

  // Envía alerta {3,1} si el sensor DHT lleva 5 segundos sin devolver lecturas válidas
  if (esperandoTimeout && (currentTime - nextTimeoutHT >= 5000UL)) {
    msj[0] = 3; msj[1] = 1;                             
    checksum = CalcularChecksum(msj, 2);                   
    Enviar(msj, 2, checksum);                              
    esperandoTimeout = false;
    nextTimeoutHT = currentTime;
  }

  leerComandosSerie();

  // Envía trama de latido {0} cada 3 segundos para mantener activo el enlace
  if (currentTime - heartbeat >= 3000UL) {
    msj[0] = 0;                                           
    checksum = CalcularChecksum(msj, 1);                   
    Enviar(msj, 1, checksum);                              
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

      // Trama {4, dist1_alto, dist1_bajo, dist2_alto, dist2_bajo, grado} (distancias en cm enteros)
      int d1 = (int)distance1;                             
      int d2 = (int)distance2;                             
      msj[0] = 4;                                          
      msj[1] = d1 >> 8;  msj[2] = d1 & 0xFF;               
      msj[3] = d2 >> 8;  msj[4] = d2 & 0xFF;               
      msj[5] = (uint8_t)grado;                             
      checksum = CalcularChecksum(msj, 6);                 
      Enviar(msj, 6, checksum);                            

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
