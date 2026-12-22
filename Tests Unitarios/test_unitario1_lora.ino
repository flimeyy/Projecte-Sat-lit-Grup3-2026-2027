//test unitario 1

#include <SoftwareSerial.h>
SoftwareSerial lora(10,11); //equivalente a  nuestro código a "mySerial"

void setup() {
  Serial.begin(9600);
  lora.begin(9600);
}

void loop() {
  Serial.println("enviando...");
  lora.print("mensaje ejemplo");
  delay(3000);

  if (lora.available()){
    String recepcion = lora.readStringUntil('\n');
    Serial.println(recepcion);
  }

  delay(3000);

}
