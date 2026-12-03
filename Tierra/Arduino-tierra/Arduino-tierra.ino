// Comunicación entre placas arduino
#include <SoftwareSerial.h>
int i;
SoftwareSerial mySerial(10, 11); // RX, TX x e
//////////////////////////////
// Led de la tierra
const int led1 = 13;
const int led_error = 12;
int esperandoTimeout = 0;
int nextTimeout = 0;
int temp = 0;
int flag = 0;

int CalcularChecksum (char msj[]) {
  int suma=0;
  int checksum;
  for (int i=0;i<strlen(msj)-3;i++) { //sumamos todos los caracteres en ascii. a diferencia del satelite, aqui no sumamos los tres ultimos caracteres, ya que sera un mensaje proviniente del satelite que vendra con su propio checksum
    suma=suma+msj[i];
  }
  checksum=suma%256; //la suma puede superar el valor 255. una manera de reducirlo es truncandolo con %256
  return checksum; //nos devuelve un numero entero, el cual sera nuestro checksum, pero en ascii
}

bool Comprobar(char msj[]) { //la función que se asegurará que los checksums que se envian son los mismos que se reciben
   char esperado[3]; //el checksum de 2 caracteres que esperamos que nos llegue (vector de 3 para el \0)
   int n=strlen(msj); //guardamos la longitud de msj porque lo usaremos varias veces en la funcion
   if ((n<4)||(msj[n-3] != '*')) //casos en los que estamos seguros que no hemos recibido el mensaje correcto
      return false;

   sprintf(esperado,"%02X",CalcularChecksum(msj));
   return strcmp(esperado,&msj[n-2])==0; //comparamos si el checksum que deberia llegar (esperado) es igual al que nos llega (ultimos 2 caracteres de msj). ponemos & para que siga leyendo desde la posicion indicada (strlen(msj)-2)
}

void setup() {
   pinMode(led1, OUTPUT);
   pinMode(led_error, OUTPUT);
   Serial.begin(19200);
   mySerial.begin(19200);
}
void loop() {
   int i = millis();
   // Comunicación entre placas arduino
   // Recepción:
   if (mySerial.available()) {
      digitalWrite(led1, HIGH);
      String data = mySerial.readString();
      data.trim();
      char cdata[44]; //hacemos una variable que lo único que hará será permitirnos trabajar con data como un char[] y asi poder usar 'Comprobar'
      data.toCharArray(cdata,44);

      if (Comprobar(cdata)){
         data.remove(data.length()-3); //como ya hemos verificado que el checksum es el correcto, eliminamos dicho checksum para trabajar con el mensaje en sí ***
         int codigo = data.substring(0).toInt();
         if (codigo == 3){
            digitalWrite(led_error, HIGH);
            Serial.print(data);
         } else if (codigo != 0) {
            Serial.print(data); // No usamos la función .println() debido a que la información recibida de la otra placa Arduino ya viene con un \n (Se envia con un .println())
            digitalWrite(led_error,LOW);
         }
         digitalWrite(led1, LOW);
         nextTimeout = millis() + 5000;
         flag = 0;
      }
      temp = millis();
      if (nextTimeout <= temp && flag == 0 && nextTimeout/temp>0){ // Hemos añadido la división para evitar que haya un error por culpa de la conversión del millis()
         digitalWrite(led_error,HIGH);
         Serial.println("3:0");
         nextTimeout = millis() + 5000;
         flag = 1;
      }
   }

   if(Serial.available()){
      String mensaje = Serial.readString();
      if (mensaje == "3")
         digitalWrite(led_error, HIGH);
      else {
         mySerial.println(mensaje);
         digitalWrite(led_error, LOW);
      }
   }
}
