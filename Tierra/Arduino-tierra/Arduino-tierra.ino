// Comunicación entre placas Arduino mediante puerto serie por software (LoRa)
#include <SoftwareSerial.h>
SoftwareSerial mySerial(10, 11); // RX = pin 10, TX = pin 11

// LEDs indicadores de estado en la estación de Tierra
const int led1 = 13;        // Indica recepción de datos desde el satélite
const int led_error = 12;   // Indica alerta o pérdida de enlace

unsigned long lastRxTime = 0;         // Último instante en que se recibió un mensaje válido del satélite
bool timeoutReported = false;         // Evita repetir la alerta de timeout mientras persista el corte
const unsigned long TIMEOUT_MS = 10000UL; // Tiempo máximo sin recibir datos antes de reportar "3:0"

String pcBuffer = "";   // Buffer de caracteres recibidos desde el PC por Serial
String satBuffer = "";  // Buffer de caracteres recibidos desde el satélite por mySerial

// Calcula el checksum de 8 bits de una trama excluyendo los últimos 3 caracteres ("*XX")
int CalcularChecksum(char msj[]) {
  int suma = 0;
  int len = strlen(msj);
  if (len < 4) return -1;
  for (int idx = 0; idx < len - 3; idx++) {
    suma += (uint8_t)msj[idx];
  }
  return suma % 256;
}

// Verifica que la trama tenga formato "*XX" y que su checksum coincida con el calculado
bool Comprobar(char msj[]) {
  char esperado[3];
  int n = strlen(msj);
  if ((n < 4) || (msj[n - 3] != '*')) {
    return false;
  }
  int calc = CalcularChecksum(msj);
  if (calc < 0) return false;
  sprintf(esperado, "%02X", calc);
  return strcmp(esperado, &msj[n - 2]) == 0;
}

void setup() {
  pinMode(led1, OUTPUT);
  pinMode(led_error, OUTPUT);
  digitalWrite(led1, LOW);
  digitalWrite(led_error, LOW);

  Serial.begin(9600);    // Comunicación con el PC / interfaz gráfica
  mySerial.begin(9600);  // Comunicación con el módulo LoRa

  pcBuffer.reserve(64);
  satBuffer.reserve(64);

  lastRxTime = millis();
}

// Valida, filtra y reenvía al PC las tramas recibidas desde el satélite
void procesarLineaSatelite(String data) {
  data.trim();
  if (data.length() == 0) return;

  // Actualiza el reloj de vigilancia de enlace al recibir actividad del satélite
  unsigned long ahora = millis();
  lastRxTime = ahora;
  timeoutReported = false;

  char cdata[64];
  data.toCharArray(cdata, sizeof(cdata));

  // Comprueba checksum si la trama contiene '*'; las tramas sin '*' pasan directamente
  bool valido = (data.indexOf('*') == -1) ? true : Comprobar(cdata);
  if (valido) {
    int codigo = data.substring(0, 1).toInt();
    if (codigo == 3) {
      // Código 3 corresponde a alertas del satélite
      digitalWrite(led_error, HIGH);
      Serial.println(data);
    } else if (codigo != 0) {
      // Reenvía telemetría útil (omite el latido "0") y apaga el LED de error
      Serial.println(data);
      digitalWrite(led_error, LOW);
    }
  }
}

// Drena posibles bytes pendientes de mySerial antes de transmitir un comando al satélite
void transmitirAlSatelite(const String& cmd) {
  while (mySerial.available() > 0) {
    char c = (char)mySerial.read();
    if (c == '\n') {
      procesarLineaSatelite(satBuffer);
      satBuffer = "";
    } else if (c != '\r' && satBuffer.length() < 63) {
      satBuffer += c;
    }
  }

  mySerial.print(cmd+'\n');
  mySerial.flush();
  delay(20); // Breve margen para estabilizar la transmisión serie
}

// Procesa los comandos enviados por el PC y los transmite hacia el satélite
void procesarComandoPC(String mensaje) {
  mensaje.trim();
  if (mensaje.length() == 0) return;

  if (mensaje == "3") {
    digitalWrite(led_error, HIGH);
    transmitirAlSatelite(mensaje);
  } else {
    transmitirAlSatelite(mensaje);
    digitalWrite(led_error, LOW);
  }
}

void loop() {
  unsigned long ahora = millis();

  // Lectura no bloqueante de tramas provenientes del satélite
  bool recibiendo = false;
  while (mySerial.available() > 0) {
    recibiendo = true;
    digitalWrite(led1, HIGH);
    char c = (char)mySerial.read();
    if (c == '\n') {
      procesarLineaSatelite(satBuffer);
      satBuffer = "";
    } else if (c != '\r') {
      if (satBuffer.length() < 63) {
        satBuffer += c;
      } else {
        satBuffer = "";
      }
    }
  }
  if (!recibiendo) {
    digitalWrite(led1, LOW);
  }

  // Detecta pérdida de comunicación si transcurren TIMEOUT_MS sin recibir nada del satélite
  if ((ahora >= lastRxTime) && ((ahora - lastRxTime) >= TIMEOUT_MS) && !timeoutReported) {
    digitalWrite(led_error, HIGH);
    Serial.println("3:0");
    timeoutReported = true;
  }

  // Lectura no bloqueante de comandos provenientes del PC
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n') {
      procesarComandoPC(pcBuffer);
      pcBuffer = "";
    } else if (c != '\r') {
      if (pcBuffer.length() < 63) {
        pcBuffer += c;
      } else {
        pcBuffer = "";
      }
    }
  }
}
