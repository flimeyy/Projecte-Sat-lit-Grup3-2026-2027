// ============================================================================
// ARDUINO DEL SATÉLITE - TELEMETRÍA, ACTUADORES Y ENLACE CIFRADO AES-256
// ============================================================================
// ¿Qué hace este código?
//   - Simula una órbita circular alrededor de la Tierra y envía coordenadas (tipo 7).
//   - Lee temperatura y humedad (DHT11), calcula medias/alertas si se pide y
//     envía datos (tipo 1 / tipo 3).
//   - Mueve un servomotor y mide distancias con dos sensores ultrasónicos (tipo 4).
//   - Emite un latido periódico (tipo 0) y balizas de turno (tipo 6), y responde
//     con ACK (tipo 8) a los comandos recibidos desde Tierra.
//
// FORMATO DE TRAMA EN AIRE (LoRa, ambos sentidos): [16][16 bytes cifrados AES-256]
// Turnos:
//   Satélite -> Tierra: telemetría (0,1,3,4,7), baliza de turno (6), ACK (8)
//   Tierra -> Satélite: comandos (1,2,4,5)

// --- 1. LIBRERÍAS ---
#include <Crypto.h>
#include <AES.h>
#include <DHT.h>
#include <SoftwareSerial.h>
#include <Servo.h>
#include <string.h>

// --- 2. CLAVE DE CIFRADO, PINES Y PARÁMETROS ---
// Clave compartida AES-256 (debe coincidir exactamente con la de Tierra)
const uint8_t AES_KEY[32] = {
  0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
  0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
  0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
  0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4
};

// Pines de hardware conectados al Arduino del satélite
constexpr uint8_t DHTPIN = 2;       // Sensor de temperatura y humedad DHT11
constexpr uint8_t DHTTYPE = DHT11;
constexpr uint8_t PIN_SERVO = 3;    // Servomotor que gira los sensores de distancia
constexpr uint8_t PIN_ECHO_2 = 6;   // Echo del sensor ultrasónico 2
constexpr uint8_t PIN_TRIG_2 = 7;   // Trigger del sensor ultrasónico 2
constexpr uint8_t PIN_ECHO_1 = 8;   // Echo del sensor ultrasónico 1
constexpr uint8_t PIN_TRIG_1 = 9;   // Trigger del sensor ultrasónico 1
constexpr uint8_t PIN_LORA_RX = 10; // Recepción LoRa
constexpr uint8_t PIN_LORA_TX = 11; // Transmisión LoRa
constexpr uint8_t PIN_LED = 12;     // LED de estado/actividad

// Intervalos temporales (en milisegundos) para tareas no bloqueantes
constexpr unsigned long FRAME_GAP_MS = 200UL;
constexpr unsigned long ORBIT_UPDATE_MS = 10000UL;   // Enviar posición orbital cada 10 s
constexpr unsigned long HEARTBEAT_MS = 3000UL;       // Latido de vida cada 3 s
constexpr unsigned long RADAR_INTERVAL_MS = 5000UL;  // Enviar distancias cada 5 s
constexpr unsigned long SERVO_STEP_MS = 1000UL;      // Mover el servo 10° cada 1 s
constexpr unsigned long DHT_ERR_TIMEOUT_MS = 5000UL; // Tiempo antes de avisar fallo del sensor DHT

// Parámetros del sistema de turnos por radio
constexpr unsigned long RX_WINDOW_MS = 350UL;      // Ventana de escucha justo después de transmitir
constexpr unsigned long TURN_BEACON_MS = 1500UL;   // Baliza periódica para ceder turno a Tierra
constexpr unsigned long GUARD_DELAY_MS = 40UL;     // Breve pausa de guarda antes de transmitir

// Constantes físicas para el cálculo orbital simplificado
constexpr double G_CONST = 6.67430e-11;            // Constante de gravitación universal
constexpr double M_EARTH = 5.97219e24;             // Masa de la Tierra (kg)
constexpr double R_EARTH = 6371000.0;              // Radio medio terrestre (m)
constexpr double ALTITUDE = 400000.0;              // Altitud orbital simulada: 400 km (tipo ISS)
constexpr double EARTH_ROTATION_RATE = 7.2921159e-5; // Velocidad angular de la Tierra (rad/s)
constexpr double TIME_COMPRESSION = 90.0;          // Acelera el tiempo para ver avanzar la órbita rápido

// --- 3. OBJETOS Y VARIABLES GLOBALES ---
AES256 aes256;
DHT dht(DHTPIN, DHTTYPE);
SoftwareSerial mySerial(PIN_LORA_RX, PIN_LORA_TX);
Servo servoMotor;

struct FrameBuffer {
  uint8_t data[32];
  uint8_t idx = 0;
  unsigned long lastByteMs = 0;
};

FrameBuffer loraBuf;  // Búfer para tramas cifradas procedentes de LoRa
FrameBuffer usbBuf;   // Búfer para pruebas locales por cable USB

// Temporizadores y estado de temperatura/humedad
bool esperandoTimeout = false;
unsigned long nextTimeoutHT = 0;
unsigned long interval = 3000UL;  // Periodo de lectura DHT (modificable con comando 5)
unsigned long inicioTemp = 0;
unsigned long heartbeat = 0;
unsigned long ultimoRadar = 0;
unsigned long servoDelay = 0;
unsigned long nextUpdate = 0;
unsigned long ultimoTurnoBeacon = 0;

uint8_t temperaturaActiva = 0;    // 0 = pausado, 1 = enviando temperatura y humedad
uint8_t mediaEnSatelite = 0;      // 0 = media en PC, 1 = media calculada aquí mismo
float temperaturas[10] = {0};     // Historial circular de las últimas 10 temperaturas
uint8_t idxTemp = 0;
float sumaTemp = 0.0f;
uint8_t contTemp = 0;
uint8_t contMedias = 0;           // Contador de medias consecutivas sobre el límite
int limiteTemp = 50;              // Umbral de alerta térmica en °C

// Estado del barrido radar y servomotor
bool rotarServo = true;
int gradoServo = 0;
bool radarActivo = true;

double realOrbitalPeriod = 0.0;
double rOrbita = 0.0;
uint8_t msj[16];  // Arreglo auxiliar para construir mensajes antes de cifrarlos

// --- 4. FUNCIONES DE INTEGRIDAD, CIFRADO Y ESCUCHA ---
uint8_t calcularChecksum(const uint8_t *buf, uint8_t n) {
  uint16_t suma = 0;
  for (uint8_t i = 0; i < n; i++) suma += buf[i];
  return static_cast<uint8_t>(suma & 0xFF);
}

bool descifrarPKCS7(const uint8_t *cifrado, uint8_t *plano, uint8_t &lenReal) {
  // Descifra un bloque AES-256 y comprueba que el relleno PKCS#7 sea válido
  aes256.decryptBlock(plano, cifrado);
  uint8_t pad = plano[15];
  if (pad == 0 || pad > 16) return false;
  for (uint8_t k = 16 - pad; k < 16; k++) {
    if (plano[k] != pad) return false;
  }
  lenReal = 16 - pad;
  return true;
}

void leerPuerto(Stream &s, FrameBuffer &fb, bool cifrado);

void escucharVentana(unsigned long duracionMs) {
  // Tras emitir por radio, escuchamos durante unos milisegundos por si Tierra responde
  unsigned long inicio = millis();
  while ((millis() - inicio) < duracionMs) {
    leerPuerto(mySerial, loraBuf, true);
    leerPuerto(Serial, usbBuf, false);
    delay(5);
  }
}

void enviarTrama(const uint8_t *datos, uint8_t n, bool abrirVentana = true) {
  if (n > 14) return;  // Máximo 14 bytes útiles para dejar sitio al checksum (1 byte) y padding (mínimo 1)

  // Escucha rápida antes de hablar para evitar colisiones con una trama entrante
  leerPuerto(mySerial, loraBuf, true);
  delay(GUARD_DELAY_MS);

  uint8_t bloquePlano[16];
  uint8_t bloqueCifrado[16];

  memcpy(bloquePlano, datos, n);
  bloquePlano[n] = calcularChecksum(datos, n);  // Añadimos byte de verificación al final

  // Rellenamos el resto hasta 16 bytes siguiendo PKCS#7
  uint8_t longitudReal = n + 1;
  uint8_t pad = 16 - longitudReal;
  memset(&bloquePlano[longitudReal], pad, pad);

  aes256.encryptBlock(bloqueCifrado, bloquePlano);

  mySerial.write(static_cast<uint8_t>(16));
  mySerial.write(bloqueCifrado, 16);
  mySerial.flush();

  ultimoTurnoBeacon = millis();
  if (abrirVentana) {
    escucharVentana(RX_WINDOW_MS);
  }
}

void enviarAck(uint8_t cmdTipo, uint8_t estado = 1) {
  // Confirma a Tierra que se recibió un comando (1 = correcto, 0 = error)
  uint8_t ack[3] = {8, cmdTipo, estado};
  enviarTrama(ack, 3, false);
}

// --- 5. SIMULACIÓN ORBITAL Y PROCESADO DE COMANDOS ---
void simularOrbita(unsigned long ms, double inclinacion, bool ecef) {
  // Avanza el ángulo orbital según el tiempo transcurrido y la compresión temporal
  double tSim = (ms / 1000.0) * TIME_COMPRESSION;
  double angulo = 2.0 * PI * (tSim / realOrbitalPeriod);
  double x = rOrbita * cos(angulo);
  double y = rOrbita * sin(angulo) * cos(inclinacion);
  double z = rOrbita * sin(angulo) * sin(inclinacion);

  // Si se activa ECEF, gira las coordenadas para descontar la rotación terrestre
  if (ecef) {
    double theta = EARTH_ROTATION_RATE * tSim;
    double xEcef = x * cos(theta) - y * sin(theta);
    double yEcef = x * sin(theta) + y * cos(theta);
    x = xEcef;
    y = yEcef;
  }

  // Empaquetamos X, Y, Z como enteros de 32 bits big-endian tras el byte de tipo (7)
  long v[3] = {static_cast<long>(x), static_cast<long>(y), static_cast<long>(z)};
  msj[0] = 7;
  for (uint8_t k = 0; k < 3; k++) {
    for (uint8_t b = 0; b < 4; b++) {
      msj[1 + 4 * k + b] = static_cast<uint8_t>((v[k] >> (24 - 8 * b)) & 0xFF);
    }
  }
  enviarTrama(msj, 13);
}

void procesarComando(const uint8_t *c, uint8_t n) {
  if (n == 0) return;

  // Breve destello del LED para confirmar visualmente la recepción de un comando
  digitalWrite(PIN_LED, HIGH);
  delay(10);
  digitalWrite(PIN_LED, LOW);

  uint8_t codigo = c[0];
  Serial.print(F("CMD RX SATELITE: tipo="));
  Serial.println(codigo);

  if (n < 2) {
    enviarAck(codigo, 0);
    return;
  }

  bool ok = true;
  switch (codigo) {
    case 1:  // Iniciar/reanudar (1) o pausar (0) telemetría de temperatura y humedad
      temperaturaActiva = (c[1] == 1) ? 1 : 0;
      break;
    case 2:  // Elegir dónde calcular la media (0 = Tierra, 1 = Satélite + límite opcional)
      if (c[1] == 0) {
        mediaEnSatelite = 0;
      } else if (c[1] == 1) {
        mediaEnSatelite = 1;
        if (n > 2) limiteTemp = c[2];
      } else {
        ok = false;
      }
      break;
    case 4:  // Fijar ángulo manual del servo (0-180°) o reactivar rotación (255)
      if (c[1] != 255) {
        gradoServo = constrain(c[1], 0, 180);
        rotarServo = false;
        servoMotor.write(gradoServo);
      } else {
        rotarServo = true;
      }
      break;
    case 5:  // Modificar periodo de muestreo del sensor DHT (en segundos)
      if (c[1] > 0) {
        interval = static_cast<unsigned long>(c[1]) * 1000UL;
      } else {
        ok = false;
      }
      break;
    default:
      ok = false;
      break;
  }

  enviarAck(codigo, ok ? 1 : 0);
}

void leerPuerto(Stream &s, FrameBuffer &fb, bool cifrado) {
  while (s.available() > 0) {
    unsigned long ahora = millis();
    if (fb.idx > 0 && (ahora - fb.lastByteMs) > FRAME_GAP_MS) {
      fb.idx = 0;
    }
    fb.lastByteMs = ahora;
    fb.data[fb.idx++] = static_cast<uint8_t>(s.read());

    if (fb.idx == 1 && fb.data[0] > 16) {
      fb.idx = 0;
    } else if (fb.idx > fb.data[0]) {
      uint8_t len = fb.data[0];
      fb.idx = 0;

      if (cifrado) {
        // Las tramas por LoRa siempre deben medir 16 bytes cifrados
        if (len != 16) return;
        uint8_t plano[16];
        uint8_t lenReal = 0;
        if (descifrarPKCS7(&fb.data[1], plano, lenReal)) {
          procesarComando(plano, lenReal);
        }
      } else {
        // Por USB (pruebas locales) aceptamos tramas sin cifrar
        procesarComando(&fb.data[1], len);
      }
    }
  }
}

inline void leerComandosSerie() {
  leerPuerto(mySerial, loraBuf, true);
  leerPuerto(Serial, usbBuf, false);
}

unsigned long medirDistanciaPulse(uint8_t trigPin, uint8_t echoPin) {
  // Emite un pulso ultrasónico de 10 µs y devuelve la duración del eco (o 0 si expira a los 30 ms)
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);
  return pulseIn(echoPin, HIGH, 30000UL);
}

// --- 6. CONFIGURACIÓN INICIAL (SETUP) ---
void setup() {
  aes256.setKey(AES_KEY, sizeof(AES_KEY));

  // Calcula radio orbital y periodo según la tercera ley de Kepler
  rOrbita = R_EARTH + ALTITUDE;
  realOrbitalPeriod = 2.0 * PI * sqrt(pow(rOrbita, 3) / (G_CONST * M_EARTH));

  Serial.begin(9600);
  mySerial.begin(9600);
  dht.begin();

  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);

  unsigned long ahora = millis();
  nextUpdate = ahora + ORBIT_UPDATE_MS;
  inicioTemp = ahora;
  heartbeat = ahora;
  ultimoRadar = ahora;
  servoDelay = ahora;
  ultimoTurnoBeacon = ahora;

  pinMode(PIN_TRIG_1, OUTPUT);
  digitalWrite(PIN_TRIG_1, LOW);
  pinMode(PIN_ECHO_1, INPUT);

  pinMode(PIN_TRIG_2, OUTPUT);
  digitalWrite(PIN_TRIG_2, LOW);
  pinMode(PIN_ECHO_2, INPUT);

  servoMotor.attach(PIN_SERVO);
  servoMotor.write(gradoServo);

  Serial.println(F("SATELITE LISTO (AES-256 + TURNOS)"));
}

// --- 7. BUCLE PRINCIPAL (LOOP) ---
void loop() {
  unsigned long now = millis();
  leerComandosSerie();

  // 1. Actualización periódica de la posición orbital
  if (now - nextUpdate >= ORBIT_UPDATE_MS) {
    simularOrbita(now, 0.0, false);
    nextUpdate = millis();
  }

  // 2. Lectura de temperatura y humedad (y cálculo opcional de media y alerta en el satélite)
  now = millis();
  if (temperaturaActiva == 1 && (now - inicioTemp >= interval)) {
    digitalWrite(PIN_LED, HIGH);
    float h = dht.readHumidity();
    float t = dht.readTemperature();

    if (isnan(h) || isnan(t)) {
      // Si el sensor devuelve error, iniciamos un temporizador antes de emitir alarma
      if (!esperandoTimeout) {
        esperandoTimeout = true;
        nextTimeoutHT = now;
      }
    } else {
      esperandoTimeout = false;
      if (mediaEnSatelite == 1) {
        // Actualizamos la media móvil de las últimas 10 temperaturas
        if (contTemp >= 10) sumaTemp -= temperaturas[idxTemp];
        temperaturas[idxTemp] = t;
        if (contTemp < 10) contTemp++;
        sumaTemp += t;

        float media = sumaTemp / contTemp;
        contMedias = (media > limiteTemp) ? (contMedias + 1) : 0;

        if (contMedias == 3) {
          // 3 medias seguidas sobre el umbral: enviamos alerta [3, 2]
          msj[0] = 3; msj[1] = 2;
          enviarTrama(msj, 2);
        } else {
          msj[0] = 1;
          msj[1] = static_cast<uint8_t>(h);
          msj[2] = static_cast<uint8_t>(t);
          msj[3] = static_cast<uint8_t>(media);
          enviarTrama(msj, 4);
        }
        idxTemp = (idxTemp + 1) % 10;
      } else {
        // Modo normal: enviamos humedad y temperatura sin media
        msj[0] = 1;
        msj[1] = static_cast<uint8_t>(h);
        msj[2] = static_cast<uint8_t>(t);
        enviarTrama(msj, 3);
      }
    }
    digitalWrite(PIN_LED, LOW);
    inicioTemp = millis();
  }

  // 3. Aviso de fallo persistente del sensor DHT11 (alerta [3, 1])
  now = millis();
  if (esperandoTimeout && (now - nextTimeoutHT >= DHT_ERR_TIMEOUT_MS)) {
    msj[0] = 3; msj[1] = 1;
    enviarTrama(msj, 2);
    esperandoTimeout = false;
    nextTimeoutHT = millis();
  }

  // 4. Latido de vida periódico (tipo 0) para que Tierra sepa que seguimos activos
  now = millis();
  if (now - heartbeat >= HEARTBEAT_MS) {
    msj[0] = 0;
    enviarTrama(msj, 1);
    heartbeat = millis();
  }

  // 5. Lectura de los dos sensores ultrasónicos y avance gradual del servomotor
  now = millis();
  if (radarActivo) {
    if (now - ultimoRadar >= RADAR_INTERVAL_MS) {
      unsigned long p1 = medirDistanciaPulse(PIN_TRIG_1, PIN_ECHO_1);
      unsigned long p2 = medirDistanciaPulse(PIN_TRIG_2, PIN_ECHO_2);
      // Convertimos microsegundos de eco a centímetros dividiendo entre ~59
      int d1 = (p1 > 0) ? static_cast<int>(p1 / 59.0f) : 0;
      int d2 = (p2 > 0) ? static_cast<int>(p2 / 59.0f) : 0;

      // Enviamos d1 y d2 en 2 bytes cada uno (big-endian) + ángulo actual
      msj[0] = 4;
      msj[1] = static_cast<uint8_t>((d1 >> 8) & 0xFF);
      msj[2] = static_cast<uint8_t>(d1 & 0xFF);
      msj[3] = static_cast<uint8_t>((d2 >> 8) & 0xFF);
      msj[4] = static_cast<uint8_t>(d2 & 0xFF);
      msj[5] = static_cast<uint8_t>(gradoServo);
      enviarTrama(msj, 6);
      ultimoRadar = millis();
    }

    now = millis();
    if (now - servoDelay >= SERVO_STEP_MS) {
      if (rotarServo) {
        gradoServo = (gradoServo + 10 > 180) ? 0 : (gradoServo + 10);
        servoMotor.write(gradoServo);
      }
      servoDelay = millis();
    }
  }

  // 6. Baliza periódica de turno (tipo 6) si ha habido silencio para ceder la palabra a Tierra
  now = millis();
  if (now - ultimoTurnoBeacon >= TURN_BEACON_MS) {
    uint8_t beacon[1] = {6};
    enviarTrama(beacon, 1);
  }
}
