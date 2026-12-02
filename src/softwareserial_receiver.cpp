#include <SoftwareSerial.h>
 
// RX, TX (GPIO14 = D5, GPIO12 = D6)
SoftwareSerial mySerial(D5, D6);
String data = "";
int dataLength = 0;
 
void setup() {
  Serial.begin(115200);
  mySerial.begin(9600); // Must match NodeMCU's baud rate!
  Serial.println("Receiver Ready...");
}
 
void serialEvent() {
  while (mySerial.available()) {
        char c = mySerial.read();
        if (c == '\n') {
            Serial.println(data);
            data = "";
        } else {
            data += c;
            dataLength++;
        }
  }
  mySerial.flush();
  Serial.print("Data Length: ");
  Serial.println(dataLength);
  dataLength = 0;
}
 
void serial_in(){
  while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n') {
            Serial.println(data);
            data = "";
        } else {
            data += c;
            dataLength++;
        }
  }
  mySerial.flush();
  Serial.print("Data Length Input: ");
  Serial.println(dataLength);
  dataLength = 0;
}
 
void loop() {
 
  serialEvent();
  mySerial.flush();
  mySerial.println("Data from Node 2..222:");
  delay(2000);
}
 