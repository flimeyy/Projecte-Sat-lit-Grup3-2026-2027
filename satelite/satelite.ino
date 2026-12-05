// Definiciones necesarias sensor de temperatura
#include <DHT.h>
#define DHTPIN 2
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);
int esperandoTimeout;
int nextTimeoutHT;

// Declaraciones comunicacion entre Arduinos
#include <SoftwareSerial.h>
SoftwareSerial mySerial(10, 11); // RX, TX

// Led y control de tiempo
const int led = 12;  // LED en el pin 13 
int interval = 3000; // 3 segundos para el LED 13
long inicio_temp;
long heartbeat;

int temperatura = 0;

int mediasat= 0;//Se activa cuando queramos calcular la media en el satélite
float temperaturas[10]={0}; //Aqui almacenaremos las 10 ultimas temperaturas

int i=0;

float suma=0;
float media;
int cont_temp=0; //Contador de temperaturas
int cont_medias=0; //Contador de medias superiores al limite

int limite;

#include <Servo.h>
#include <string.h>
Servo servoMotor;

int rotar = true;
int grado = 0;
int ejecutar = 1;
// Pines del sensor ultrasonidos
const int trigPin1 = 9;
const int echoPin1 = 8;
const int trigPin2 = 7;
const int echoPin2 = 6;

// Variables del sensor ultrasonidos
float time1,time2,distance1,distance2;
long time;

// Constantes gravitación
const double G = 6.67430e-11;  // Gravitational constant (m^3 kg^-1 s^-2)
const double M = 5.97219e24;   // Mass of Earth (kg)
const double R_EARTH = 6371000;  // Radius of Earth (meters)
const double ALTITUDE = 400000;  // Altitude of satellite above Earth's surface (meters)
const double EARTH_ROTATION_RATE = 7.2921159e-5;  // Earth's rotational rate (radians/second)
const unsigned long MILLIS_BETWEEN_UPDATES = 1000; // Time in milliseconds between each orbit simulation update
const double  TIME_COMPRESSION = 90.0; // Time compression factor (90x)
unsigned long nextUpdate; // Time in milliseconds when the next orbit simulation update should occur
double real_orbital_period;  // Real orbital period of the satellite (seconds)
double r;  // Total distance from Earth's center to satellite (meters)

long servo_dellay;

char msj[40]; //el mensaje (sin el checksum) que queramos enviar se guardará en esta variable
int checksum;

int CalcularChecksum (char msj[]) {
  int suma=0;
  int checksum;
  for (int i=0;i<strlen(msj);i++){ //sumamos todos los caracteres en ascii
    suma=suma+msj[i];
  }
  checksum=suma%256; //la suma puede superar el valor 255. una manera de reducirlo es truncandolo con %256
  return checksum; //nos devuelve un numero entero, el cual sera nuestro checksum, pero en ascii
}

void Enviar (char msj[], int checksum) { //con esta funcion asiremos el mensaje al checksum y lo enviaremos
  char checkmsj[44]; //el mensaje que enviaremos finalmente, con el checksum inlcuido
  sprintf(checkmsj, "%s*%02X", msj, checksum); //la variable checkmsj será el string msj y el checksum convertido en hexadecimal (X) con dos dígitos (2), separados por un asterisco.
  mySerial.println(checkmsj); //enviamos checkmsj, que es el mensaje con el checksum inlcuido
}

void setup() {
  nextUpdate = MILLIS_BETWEEN_UPDATES;  
  r = R_EARTH + ALTITUDE;
  real_orbital_period = 2 * PI * sqrt(pow(r, 3) / (G * M));

  Serial.begin(19200);
  mySerial.begin(19200);
  dht.begin();
  pinMode(led, OUTPUT);
  digitalWrite(led, LOW);
  inicio_temp = millis();
  heartbeat = millis();

  time = millis();
  pinMode(trigPin1, OUTPUT);
  digitalWrite(trigPin1,LOW);
  pinMode(echoPin1, INPUT);

  pinMode(trigPin2, OUTPUT);
  digitalWrite(trigPin2,LOW);
  pinMode(echoPin2, INPUT);
  servoMotor.attach(3);

  servo_dellay = millis();
}

void simulate_orbit(unsigned long millis, double inclination, int ecef) {
  double time = (millis / 1000) * TIME_COMPRESSION;  // Real orbital time
  double angle = 2 * PI * (time / real_orbital_period);  // Angle in radians
  double x = r * cos(angle);  // X-coordinate (meters)
  double y = r * sin(angle) * cos(inclination);  // Y-coordinate (meters)
  double z = r * sin(angle) * sin(inclination);  // Z-coordinate (meters)

  if (ecef) {
      double theta = EARTH_ROTATION_RATE * time;
      double x_ecef = x * cos(theta) - y * sin(theta);
      double y_ecef = x * sin(theta) + y * cos(theta);
      x = x_ecef;
      y = y_ecef;
  }

  // Send the data to the serial port
  Serial.print("Time: ");
  Serial.print(time);
  Serial.print(" s | Position: (X: ");
  Serial.print(x);
  Serial.print(" m, Y: ");
  Serial.print(y);
  Serial.print(" m, Z: ");
  Serial.print(z);
  Serial.println(" m)");

  // Mandamos la información a la tierra
  mySerial.print("7:");
  // mySerial.print(time); // El tiempo no nos interesa. Es información irrelevante para la gráfica.
  // mySerial.print(":"); 
  mySerial.print(x);
  mySerial.print(":");
  mySerial.print(y);
  mySerial.print(":");
  mySerial.println(z);
}

void loop() {
  unsigned long currentTime = millis();
  if(currentTime>nextUpdate) {
      simulate_orbit(currentTime, 0, 0);
      nextUpdate = currentTime + MILLIS_BETWEEN_UPDATES;
  }
  
  if (mySerial.available()) {
      String comando = mySerial.readString();
      int fin=comando.indexOf(':',0);
      int codigo = comando.substring(0, fin).toInt();
      Serial.println(comando);
      if (codigo == 1){
        //Serial.println(codigo);
        codigo = comando.substring(fin+1, fin+2).toInt();
        if (codigo == 0){
          temperatura = 0;
        }
        if (codigo == 1){
          //Serial.println("f");
          temperatura = 1;
        }
      }
      else if(codigo == 2){
        codigo = comando.substring(fin+1, fin+2).toInt();
        if (codigo == 0){
          mediasat = 0;
        }
        if (codigo == 1){
          mediasat = 1;
          limite = comando.substring(4,7).toInt();
          Serial.println(limite);
        }
      }
      else if (codigo == 4){
        int fin2 = comando.indexOf(':',2);
        int mensaje = comando.substring(fin+1,fin2).toInt();
        if (mensaje != -1){
          grado = mensaje;
          rotar = false;
        } else {
          rotar = true;
        }
      }
      else if (codigo == 5){
        int fin2 = comando.indexOf(':',2);
        int mensaje = comando.substring(fin+1,fin2).toInt();
        interval = mensaje*1000;
      }
  }

  if ((millis() - inicio_temp >= interval) && (temperatura == 1)) {
    //Serial.println("F");
    digitalWrite(led, HIGH);
    float h = dht.readHumidity();
    float t = dht.readTemperature();
    if ((isnan(h)) || (isnan(t))){
      if (esperandoTimeout == false){
        esperandoTimeout = true;
        nextTimeoutHT = millis(); // 5 segundos
      }
    }
    else {
      esperandoTimeout = false;
      if (mediasat==1){
        temperaturas[i]=t;
        cont_temp++;
        suma += t;

        if (cont_temp == 10){
          suma -= temperaturas[0];
          media=suma/10;
        } else if (cont_temp > 10){
          suma -= temperaturas[i+1];
          media = suma/10;
        }
        else
          media=suma/cont_temp;
        //Serial.println(suma, media);
        
        if (media>limite)
          cont_medias++;
        else 
          cont_medias=0;
        
        if (cont_medias==3) { //las tres últimas medias de temperatura han superado el límite
          sprintf(msj, "3:2");
          checksum=CalcularChecksum(msj);
          Enviar(msj,checksum);

        } else {
          //montamos el mensaje que enviaremos
          char sh[10], st[10], smedia[10];
          dtostrf(h,1,2,sh);
          dtostrf(t,1,2,st);
          dtostrf(media,1,2,smedia);
          sprintf(msj, "1:%s:%s:%s", sh,st,smedia);
          checksum=CalcularChecksum(msj);
          Enviar(msj,checksum);


        }
        i++; //Para las temperaturas
        if (i>=10)
          i=0;
        //Serial.println(i);
      }
      else{
        //Serial.println("Funciona");
        //montamos el mensaje que enviaremos
          char sh[10], st[10];
          dtostrf(h,1,2,sh);
          dtostrf(t,1,2,st);
          sprintf(msj, "1:%s:%s", sh,st);
          checksum=CalcularChecksum(msj);
          Enviar(msj,checksum);
      }
    }
    digitalWrite(led,LOW);
    // Siguiente instante en el que habrá que cambiar
    inicio_temp = millis();
  }
  if (esperandoTimeout && (millis() - nextTimeoutHT >= 5000)){
    sprintf(msj, "3:1");
    checksum=CalcularChecksum(msj);
    Enviar(msj,checksum);

    esperandoTimeout = false;
    nextTimeoutHT = millis();
  }

  if (millis() - heartbeat >= 3000){
  
    sprintf(msj, "0");
    checksum=CalcularChecksum(msj);
    Enviar(msj,checksum);
    
    heartbeat = millis();
  }

  //Radar
  if (ejecutar){    
    // SENSOR ULTRASONIDOS
    digitalWrite(trigPin1,HIGH);
    delay(10);  //Mandamos una pulsación al trigger del sensor ultrasonido de 10 milisegundos.
    digitalWrite(trigPin1,LOW);
    time1 = pulseIn(echoPin1,HIGH); // El pulseIn nos permite medir el ancho de pulso (el tiempo que tarda en volver el sonido enviado con el trigger)

    digitalWrite(trigPin2,HIGH); // Repetimos el priceso explicado  para el segundo sensor ultrasonidos
    delay(10);
    digitalWrite(trigPin2,LOW);
    time2 = pulseIn(echoPin2,HIGH);

    if (millis()-time >= 5000){
      distance1 = time1/59; // "https://naylampmechatronics.com/blog/10_tutorial-de-arduino-y-sensor-ultrasonico-hc-sr04.html" hace una demostración matemática de como dividir los milisegundos del sensor por 59 nos permite obtener la distancia en cm.
      distance2 = time2/59;
      //montamos el mensaje que enviaremos
      char sdistance1[10], sdistance2[10], sgrado[10];
      dtostrf(distance1,1,2,sdistance1);
      dtostrf(distance2,1,2,sdistance2);
      dtostrf(grado,1,2,sgrado);
      sprintf(msj, "4:%s:%s:%s", sdistance1,sdistance2,sgrado); // Mandamos toda la información en el formato establecido por Ramón: id:distancia1:distancia2:pos_servomotor
      checksum=CalcularChecksum(msj);
      Enviar(msj,checksum);
      
      time = millis();
      // OJO: Este código supone que el clima es perfecto (25ºC). Para la versión 4, planeamos tener en cuenta el clima que hará para calcular la velocidad del sonido en ese ambiente.
      ///////////////////////////////////////////////////////////
    }
    
  if (millis() - servo_dellay >= 1000){
    if (rotar && grado < 180){ // Generamos un bucle donde el servomotor girará (casi) constantemente sin interrupciones (es decir, cada ejecución del código, el servomotor aumentará 1º su rotación)
        grado=grado+10;
      } else if (rotar) {
        grado=0; // En el caso de que el grado sea igual (o, en caso de error, mayor a 180º), el
      }
      servoMotor.write(grado);
      servo_dellay = millis();
    }
  }
}

