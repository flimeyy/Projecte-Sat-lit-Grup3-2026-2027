// FORMATO DE TRAMA:
//   Satélite <-> Tierra (LoRa): [16][16 bytes cifrados AES-256]
//   Tierra -> PC (USB):         [len][tipo][datos...]   (ya descifrada y validada, sin checksum)
//   PC -> Tierra (USB):         [len][tipo][datos...]   (se cifra con AES-256 antes de enviar al satélite)

// Librerías criptográficas para AES-256 (instalar "Crypto" de Rhys Weatherley)
#include <Crypto.h>
#include <AES.h>

// Clave simétrica compartida de 256 bits (32 bytes) - DEBE SER IDÉNTICA EN EL SATÉLITE
const uint8_t AES_KEY[32] = {


  0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
  0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
  0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
  0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4
};
AES256 aes256; // Objeto cifrador/descifrador AES-256

// Comunicación entre placas Arduino mediante puerto serie por software (LoRa)
#include <SoftwareSerial.h>
SoftwareSerial mySerial(10, 11); // RX = pin 10, TX = pin 11

// LEDs indicadores de estado en la estación de Tierra
const int led1 = 13;        // Indica recepción de datos desde el satélite
const int led_error = 12;   // Indica alerta o pérdida de enlace

unsigned long lastRxTime = 0;             // Último instante en que se recibió un mensaje válido del satélite
bool timeoutReported = false;             // Evita repetir la alerta de timeout mientras persista el corte
const unsigned long TIMEOUT_MS = 10000UL; // Tiempo máximo sin recibir datos antes de reportar la alerta {3,0}

uint8_t pcBuffer[32];       
uint8_t pcIdx = 0;          
unsigned long pcUltimo = 0; 
uint8_t satBuffer[32];      // Buffer ampliado para tramas cifradas de 16 bytes + len
uint8_t satIdx = 0;        
unsigned long satUltimo = 0;

// Calcula el checksum de 8 bits sumando los n primeros bytes
int CalcularChecksum(uint8_t msj[], uint8_t n) {   
  int suma = 0;
  for (int idx = 0; idx < n; idx++) {             
    suma += msj[idx];                              
  }
  return suma % 256;
}

// Verifica que el último byte de la trama (n bytes: tipo + datos + checksum) coincida con el checksum calculado
bool Comprobar(uint8_t msj[], uint8_t n) {         
  if (n < 2) return false;                         
  return CalcularChecksum(msj, n - 1) == msj[n - 1];   
}

void setup() {
  // Inicializa el motor criptográfico con la clave de 256 bits
  aes256.setKey(AES_KEY, sizeof(AES_KEY));

  pinMode(led1, OUTPUT);
  pinMode(led_error, OUTPUT);
  digitalWrite(led1, LOW);
  digitalWrite(led_error, LOW);

  Serial.begin(9600);    // Comunicación con el PC / interfaz gráfica
  mySerial.begin(9600);  // Comunicación con el módulo LoRa

  lastRxTime = millis();
}

// Acumula bytes de un puerto; devuelve true cuando hay una trama completa
bool leerTrama(Stream &s, uint8_t *buf, uint8_t &idx, unsigned long &ultimo) {
  while (s.available() > 0) {
    unsigned long ahora = millis();
    if (idx > 0 && ahora - ultimo > 200UL) idx = 0;   // Trama cortada: resincroniza
    ultimo = ahora;
    buf[idx++] = (uint8_t)s.read();
    if (idx == 1 && buf[0] > 16) {
      idx = 0;                                        // Longitud imposible (máx 16): descarta
    } else if (idx > buf[0]) {
      idx = 0;
      return true;                                    // Trama completa
    }
  }
  return false;
}

// Descifra AES-256, retira relleno PKCS#7, valida checksum y reenvía al PC
void procesarTramaSatelite(uint8_t *buf, uint8_t n) {
  // Toda trama cifrada procedente del satélite debe tener exactamente 16 bytes
  if (n != 16) return;                                 

  uint8_t plano[16];
  aes256.decryptBlock(plano, buf);

  // Valida y extrae el relleno PKCS#7
  uint8_t pad = plano[15];
  if (pad == 0 || pad > 16) return; // Clave incorrecta o ruido en el canal
  for (uint8_t k = 16 - pad; k < 16; k++) {
    if (plano[k] != pad) return;    // Integridad de padding fallida
  }

  uint8_t lenReal = 16 - pad; // Longitud de [tipo][datos...][checksum]

  // Comprueba el checksum sobre la trama ya descifrada
  bool valido = Comprobar(plano, lenReal);                    
  if (valido) {
    // Actualiza el reloj de vigilancia solo tras autenticar con éxito la trama descifrada
    lastRxTime = millis();
    timeoutReported = false;

    int codigo = plano[0];                            
    if (codigo == 3) {
      // Código 3 corresponde a alertas del satélite
      digitalWrite(led_error, HIGH);
      Serial.write((uint8_t)(lenReal - 1));                 
      Serial.write(plano, lenReal - 1);                      
    } else if (codigo != 0) {
      // Reenvía telemetría útil (omite el latido 0) y apaga el LED de error
      Serial.write((uint8_t)(lenReal - 1));                 
      Serial.write(plano, lenReal - 1);                       
      digitalWrite(led_error, LOW);
    }
  }
}

// Drena posibles bytes pendientes de mySerial, cifra el comando en AES-256 y lo transmite
void transmitirAlSatelite(uint8_t *buf, uint8_t n) {
  if (n == 0 || n > 15) return; // Necesita al menos 1 byte de padding PKCS#7 dentro del bloque de 16B

  while (leerTrama(mySerial, satBuffer, satIdx, satUltimo)) {   
    procesarTramaSatelite(&satBuffer[1], satBuffer[0]);          
  }

  uint8_t bloquePlano[16];
  uint8_t bloqueCifrado[16];

  // Copia el comando y aplica relleno PKCS#7 hasta completar 16 bytes
  memcpy(bloquePlano, buf, n);
  uint8_t pad = 16 - n;
  for (uint8_t k = n; k < 16; k++) {
    bloquePlano[k] = pad;
  }

  // Cifra con AES-256 y envía [16][bloque_cifrado] por LoRa
  aes256.encryptBlock(bloqueCifrado, bloquePlano);

  mySerial.write((uint8_t)16);                            
  mySerial.write(bloqueCifrado, 16);                            
  mySerial.flush();
}

// Procesa los comandos enviados por el PC y los transmite cifrados hacia el satélite
void procesarComandoPC(uint8_t *buf, uint8_t n) {     
  if (n == 0) return;                              

  if (buf[0] == 3) {                                 
    digitalWrite(led_error, HIGH);                     
  } else {
    transmitirAlSatelite(buf, n);                     
    digitalWrite(led_error, LOW);
  }
}

void loop() {
  unsigned long ahora = millis();

  // Lectura no bloqueante de tramas cifradas provenientes del satélite
  bool recibiendo = false;
  if (mySerial.available() > 0) {                    
    recibiendo = true;
    digitalWrite(led1, HIGH);
  }
  while (leerTrama(mySerial, satBuffer, satIdx, satUltimo)) {   
    procesarTramaSatelite(&satBuffer[1], satBuffer[0]);          
  }
  if (!recibiendo) {
    digitalWrite(led1, LOW);
  }

  // Detecta pérdida de comunicación si transcurren TIMEOUT_MS sin recibir nada válido del satélite
  if ((ahora >= lastRxTime) && ((ahora - lastRxTime) >= TIMEOUT_MS) && !timeoutReported) {
    digitalWrite(led_error, HIGH);
    uint8_t alerta[3] = {2, 3, 0};                    
    Serial.write(alerta, 3);                          
    timeoutReported = true;
  }

  // Lectura no bloqueante de comandos provenientes del PC
  while (leerTrama(Serial, pcBuffer, pcIdx, pcUltimo)) { 
    procesarComandoPC(&pcBuffer[1], pcBuffer[0]);          
  }
}
