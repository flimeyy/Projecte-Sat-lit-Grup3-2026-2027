//test unitario 2

#include <SoftwareSerial.h>
SoftwareSerial lora(10,11); //equivalente a  nuestro código a "mySerial"

void setup() {
  Serial.begin(9600);
  lora.begin(9600);
}

void loop() {
  if (lora.available()){
    String recepcion = lora.readStringUntil('\n');
    Serial.print("Se ha recibido:");
    Serial.println(recepcion);
    lora.println("recibido");
  }

  delay(3000);
}


