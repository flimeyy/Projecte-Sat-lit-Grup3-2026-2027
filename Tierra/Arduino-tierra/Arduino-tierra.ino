// ============================================================================
// ARDUINO DE TIERRA - PASARELA CRIPTOGRÁFICA (USB <-> LoRa AES-256)
// ============================================================================
// ¿Qué hace este código?
//   - Recibe telemetría cifrada por radio LoRa desde el satélite, la descifra,
//     comprueba su integridad y la reenvía al PC por USB.
//   - Recibe comandos desde el PC, los pone en cola y los envía por turnos
//     esperando confirmación (ACK) con reintentos si se pierde un paquete.
//   - Enciende un LED de error si deja de llegar señal durante TIMEOUT_MS.
//
// FORMATO DE TRAMA:
//   Satélite <-> Tierra (LoRa): [16][16 bytes cifrados AES-256]
//   Tierra -> PC (USB):         [len][tipo][datos...]
//   PC -> Tierra (USB):         [len][tipo][datos...]

// --- 1. LIBRERÍAS ---
#include <Crypto.h>
#include <AES.h>
#include <SoftwareSerial.h>
#include <string.h>

// --- 2. CLAVE DE CIFRADO, PINES Y PARÁMETROS ---
// Clave compartida AES-256 (debe coincidir exactamente con la del satélite)
const uint8_t AES_KEY[32] = {
  0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
  0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
  0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
  0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4
};

// Pines de conexión del módulo LoRa y LEDs indicadores
constexpr uint8_t PIN_LORA_RX = 10;  // Recibe datos del transmisor LoRa
constexpr uint8_t PIN_LORA_TX = 11;  // Envía datos al transmisor LoRa
constexpr uint8_t PIN_LED_RX = 13;   // Parpadea cuando hay actividad entrante en LoRa
constexpr uint8_t PIN_LED_ERR = 12;  // Se enciende ante alertas o pérdida de enlace

constexpr unsigned long TIMEOUT_MS = 10000UL;    // 10 s sin recibir nada = alerta de desconexión
constexpr unsigned long FRAME_GAP_MS = 200UL;    // Tiempo máximo entre bytes de una misma trama

// Parámetros de la cola de comandos y turnos de transmisión
constexpr uint8_t MAX_COLA = 8;                  // Máximo de comandos pendientes en espera
constexpr unsigned long ACK_TIMEOUT_MS = 1200UL; // Tiempo de espera antes de reintentar un comando
constexpr unsigned long TX_SLOT_DELAY_MS = 90UL; // Pausa tras recibir para respetar el turno de radio
constexpr uint8_t MAX_REINTENTOS = 5;            // Intentos máximos antes de descartar un comando

// --- 3. ESTRUCTURAS Y VARIABLES GLOBALES ---
// Representa un comando que espera ser enviado y confirmado por el satélite
struct CmdItem {
  uint8_t data[15];
  uint8_t len = 0;
  uint8_t retries = 0;
  unsigned long lastSentMs = 0;
  bool waitingAck = false;
};

AES256 aes256;
SoftwareSerial mySerial(PIN_LORA_RX, PIN_LORA_TX);

// Búfer temporal para reconstruir tramas byte a byte desde USB o LoRa
struct FrameBuffer {
  uint8_t data[32];
  uint8_t idx = 0;
  unsigned long lastByteMs = 0;
};

FrameBuffer pcBuf;   // Acumula bytes procedentes del PC (USB)
FrameBuffer satBuf;  // Acumula bytes procedentes del satélite (LoRa)

// Cola circular FIFO de comandos pendientes de confirmar
CmdItem colaCmd[MAX_COLA];
uint8_t colaHead = 0;   // Índice del siguiente comando a enviar/confirmar
uint8_t colaTail = 0;   // Índice donde se insertará el próximo comando nuevo
uint8_t colaCount = 0;  // Cuántos comandos hay actualmente en la cola

unsigned long lastRxTime = 0;      // Cuándo llegó el último mensaje válido del satélite
unsigned long rxTurnReadyAt = 0;   // Momento exacto en que se puede emitir respuesta
bool pendingTxTurn = false;        // true cuando disponemos de un turno de transmisión abierto
bool timeoutReported = false;      // Evita repetir el aviso de desconexión en bucle

// --- 4. FUNCIONES DE INTEGRIDAD, CIFRADO Y LECTURA ---
uint8_t calcularChecksum(const uint8_t *msj, uint8_t n) {
  // Suma simple módulo 256 para detectar si un paquete llegó alterado
  uint16_t suma = 0;
  for (uint8_t i = 0; i < n; i++) suma += msj[i];
  return static_cast<uint8_t>(suma & 0xFF);
}

bool comprobarChecksum(const uint8_t *msj, uint8_t n) {
  // El último byte contiene el checksum del resto de la trama
  return (n >= 2) && (calcularChecksum(msj, n - 1) == msj[n - 1]);
}

bool descifrarPKCS7(const uint8_t *cifrado, uint8_t *plano, uint8_t &lenReal) {
  // Descifra un bloque de 16 bytes con AES-256
  aes256.decryptBlock(plano, cifrado);
  // El último byte indica cuántos bytes de relleno PKCS#7 se añadieron al final
  uint8_t pad = plano[15];
  if (pad == 0 || pad > 16) return false;
  // Verificamos que todos los bytes de relleno tengan exactamente ese valor
  for (uint8_t k = 16 - pad; k < 16; k++) {
    if (plano[k] != pad) return false;
  }
  lenReal = 16 - pad;
  return true;
}

bool leerTrama(Stream &s, FrameBuffer &fb) {
  // Reconstruye una trama [longitud][datos...] y descarta ruido o tramas cortadas
  while (s.available() > 0) {
    unsigned long ahora = millis();
    // Si pasó demasiado tiempo desde el byte anterior, reiniciamos el búfer
    if (fb.idx > 0 && (ahora - fb.lastByteMs) > FRAME_GAP_MS) {
      fb.idx = 0;
    }
    fb.lastByteMs = ahora;
    fb.data[fb.idx++] = static_cast<uint8_t>(s.read());

    // El primer byte (longitud) nunca puede superar 16 bytes en este protocolo
    if (fb.idx == 1 && fb.data[0] > 16) {
      fb.idx = 0;
    } else if (fb.idx > fb.data[0]) {
      // Ya recibimos el byte de longitud + todos los bytes anunciados
      fb.idx = 0;
      return true;
    }
  }
  return false;
}

// --- 5. GESTIÓN DE COLA, CIFRADO SALIENTE Y PROCESADO ---
void encolarComando(const uint8_t *buf, uint8_t n) {
  if (n == 0 || n > 15 || colaCount >= MAX_COLA) return;
  CmdItem &item = colaCmd[colaTail];
  memcpy(item.data, buf, n);
  item.len = n;
  item.retries = 0;
  item.lastSentMs = 0;
  item.waitingAck = false;
  colaTail = (colaTail + 1) % MAX_COLA;
  colaCount++;
}

void transmitirAlSatelite(const uint8_t *buf, uint8_t n) {
  if (n == 0 || n > 15) return;

  // Rellenamos el bloque hasta 16 bytes usando PKCS#7 antes de cifrar
  uint8_t bloquePlano[16];
  uint8_t bloqueCifrado[16];

  memcpy(bloquePlano, buf, n);
  uint8_t pad = 16 - n;
  memset(&bloquePlano[n], pad, pad);

  aes256.encryptBlock(bloqueCifrado, bloquePlano);

  // Enviamos primero el tamaño fijo (16) y después los 16 bytes cifrados
  mySerial.write(static_cast<uint8_t>(16));
  mySerial.write(bloqueCifrado, 16);
  mySerial.flush();
}

void procesarTramaSatelite(const uint8_t *buf, uint8_t n) {
  if (n != 16) return;

  uint8_t plano[16];
  uint8_t lenReal = 0;
  // Descartamos el mensaje si no se descifra correctamente o falla el checksum
  if (!descifrarPKCS7(buf, plano, lenReal)) return;
  if (!comprobarChecksum(plano, lenReal)) return;

  unsigned long ahora = millis();
  lastRxTime = ahora;
  timeoutReported = false;

  // Al recibir del satélite, se abre una ventana corta para poder responder
  pendingTxTurn = true;
  rxTurnReadyAt = ahora + TX_SLOT_DELAY_MS;

  uint8_t codigo = plano[0];
  uint8_t payloadLen = lenReal - 1;  // Quitamos el byte final de checksum

  // Código 8 = ACK (confirmación) de un comando enviado previamente
  if (codigo == 8 && payloadLen >= 2) {
    if (colaCount > 0 && colaCmd[colaHead].data[0] == plano[1]) {
      // Sacamos el comando confirmado de la cola
      colaHead = (colaHead + 1) % MAX_COLA;
      colaCount--;
      pendingTxTurn = false;
    }
    return;
  }

  // Código 6 = baliza de turno (solo sincroniza la radio, no se reenvía al PC)
  if (codigo == 6) {
    return;
  }

  // Código 3 = alerta: encendemos el LED de error y la enviamos al PC
  if (codigo == 3) {
    digitalWrite(PIN_LED_ERR, HIGH);
    Serial.write(payloadLen);
    Serial.write(plano, payloadLen);
  } else if (codigo != 0) {
    // Reenviamos cualquier telemetría útil (temperatura, radar, órbita) al PC
    Serial.write(payloadLen);
    Serial.write(plano, payloadLen);
    digitalWrite(PIN_LED_ERR, LOW);
  }
}

void procesarComandoPC(const uint8_t *buf, uint8_t n) {
  if (n == 0) return;

  // El comando 3 solo se usa desde Tierra para encender el indicador de alerta local
  if (buf[0] == 3) {
    digitalWrite(PIN_LED_ERR, HIGH);
  } else {
    // El resto se encola para enviarse al satélite en el próximo turno disponible
    encolarComando(buf, n);
    digitalWrite(PIN_LED_ERR, LOW);
  }
}

void gestionarColaTurnos(unsigned long ahora) {
  if (colaCount == 0) return;

  CmdItem &actual = colaCmd[colaHead];

  // Si expiró la espera de ACK, incrementamos reintentos o descartamos si supera el máximo
  if (actual.waitingAck && (ahora - actual.lastSentMs >= ACK_TIMEOUT_MS)) {
    actual.waitingAck = false;
    actual.retries++;
    if (actual.retries >= MAX_REINTENTOS) {
      colaHead = (colaHead + 1) % MAX_COLA;
      colaCount--;
      return;
    }
  }

  // Si tenemos turno abierto y ya pasó el margen de guarda, enviamos el comando
  if (!actual.waitingAck && pendingTxTurn && (long)(ahora - rxTurnReadyAt) >= 0) {
    transmitirAlSatelite(actual.data, actual.len);
    actual.lastSentMs = ahora;
    actual.waitingAck = true;
    pendingTxTurn = false;
  }
}

// --- 6. CONFIGURACIÓN INICIAL (SETUP) ---
void setup() {
  aes256.setKey(AES_KEY, sizeof(AES_KEY));

  pinMode(PIN_LED_RX, OUTPUT);
  pinMode(PIN_LED_ERR, OUTPUT);
  digitalWrite(PIN_LED_RX, LOW);
  digitalWrite(PIN_LED_ERR, LOW);

  Serial.begin(9600);    // Comunicación USB con Control.py
  mySerial.begin(9600);  // Comunicación serie con el módulo LoRa
  lastRxTime = millis();
}

// --- 7. BUCLE PRINCIPAL (LOOP) ---
void loop() {
  unsigned long ahora = millis();

  // Encendemos el LED de recepción mientras haya bytes entrantes por LoRa
  bool hayDatosLora = mySerial.available() > 0;
  digitalWrite(PIN_LED_RX, hayDatosLora ? HIGH : LOW);

  // 1. Leer y procesar paquetes de radio procedentes del satélite
  while (leerTrama(mySerial, satBuf)) {
    procesarTramaSatelite(&satBuf.data[1], satBuf.data[0]);
  }

  // 2. Comprobar pérdida de señal prolongada y notificar al PC con alerta [3, 0]
  if (!timeoutReported && (((long)ahora - (long)lastRxTime) >= (long)TIMEOUT_MS)) {
    digitalWrite(PIN_LED_ERR, HIGH);
    const uint8_t alerta[3] = {2, 3, 0};
    Serial.write(alerta, sizeof(alerta));
    timeoutReported = true;
  }

  // 3. Leer comandos enviados desde Control.py por cable USB
  while (leerTrama(Serial, pcBuf)) {
    procesarComandoPC(&pcBuf.data[1], pcBuf.data[0]);
  }

  // 4. Despachar el siguiente comando en cola o gestionar reintentos
  gestionarColaTurnos(millis());
}
