// FORMATO DE TRAMA (mismo que en el satélite):
//   Satélite -> Tierra:  [len][tipo][datos...][checksum]   (len = bytes que siguen a len)
//   Tierra -> Satélite:  [len][tipo][datos...]             (sin checksum)
//   Tierra -> PC:        [len][tipo][datos...]             (ya validada, sin checksum)
//   PC -> Tierra:        [len][tipo][datos...]             (se reenvía tal cual al satélite)

// Comunicación entre placas Arduino mediante puerto serie por software (LoRa)
#include <SoftwareSerial.h>
SoftwareSerial mySerial(10, 11); // RX = pin 10, TX = pin 11

// LEDs indicadores de estado en la estación de Tierra
const int led1 = 13;        // Indica recepción de datos desde el satélite
const int led_error = 12;   // Indica alerta o pérdida de enlace

unsigned long lastRxTime = 0;         // Último instante en que se recibió un mensaje válido del satélite
bool timeoutReported = false;         // Evita repetir la alerta de timeout mientras persista el corte
const unsigned long TIMEOUT_MS = 10000UL; // Tiempo máximo sin recibir datos antes de reportar la alerta {3,0}

uint8_t pcBuffer[16];       
uint8_t pcIdx = 0;          
unsigned long pcUltimo = 0; 
uint8_t satBuffer[16];      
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
  pinMode(led1, OUTPUT);
  pinMode(led_error, OUTPUT);
  digitalWrite(led1, LOW);
  digitalWrite(led_error, LOW);

  Serial.begin(9600);    // Comunicación con el PC / interfaz gráfica
  mySerial.begin(9600);  // Comunicación con el módulo LoRa

  lastRxTime = millis();
}

//acumula bytes de un puerto; devuelve true cuando hay una trama completa
bool leerTrama(Stream &s, uint8_t *buf, uint8_t &idx, unsigned long &ultimo) {
  while (s.available() > 0) {
    unsigned long ahora = millis();
    if (idx > 0 && ahora - ultimo > 200UL) idx = 0;   // Trama cortada: resincroniza
    ultimo = ahora;
    buf[idx++] = (uint8_t)s.read();
    if (idx == 1 && buf[0] > 15) {
      idx = 0;                                        // Longitud imposible: descarta
    } else if (idx > buf[0]) {
      idx = 0;
      return true;                                    // Trama completa
    }
  }
  return false;
}

// Valida, filtra y reenvía al PC las tramas recibidas desde el satélite
void procesarTramaSatelite(uint8_t *buf, uint8_t n) {
  if (n == 0) return;                                 

  // Actualiza el reloj de vigilancia de enlace al recibir actividad del satélite
  unsigned long ahora = millis();
  lastRxTime = ahora;
  timeoutReported = false;


  // Comprueba siempre el checksum (todas las tramas del satélite lo llevan)
  bool valido = Comprobar(buf, n);                    
  if (valido) {
    int codigo = buf[0];                            
    if (codigo == 3) {
      // Código 3 corresponde a alertas del satélite
      digitalWrite(led_error, HIGH);
      Serial.write((uint8_t)(n - 1));                 
      Serial.write(buf, n - 1);                      
    } else if (codigo != 0) {
      // Reenvía telemetría útil (omite el latido 0) y apaga el LED de error
      Serial.write((uint8_t)(n - 1));                 
      Serial.write(buf, n - 1);                       
      digitalWrite(led_error, LOW);
    }
  }
}

// Drena posibles bytes pendientes de mySerial antes de transmitir un comando al satélite
void transmitirAlSatelite(uint8_t *buf, uint8_t n) {  
  while (leerTrama(mySerial, satBuffer, satIdx, satUltimo)) {   
    procesarTramaSatelite(&satBuffer[1], satBuffer[0]);          
  }

  mySerial.write(n);                            
  mySerial.write(buf, n);                            
  mySerial.flush();
}

// Procesa los comandos enviados por el PC y los transmite hacia el satélite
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

  // Lectura no bloqueante de tramas provenientes del satélite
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

  // Detecta pérdida de comunicación si transcurren TIMEOUT_MS sin recibir nada del satélite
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