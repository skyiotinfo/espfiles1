#include <SoftwareSerial.h>
 
// RX, TX (GPIO14 = D5, GPIO12 = D6)
SoftwareSerial mySerial(D5, D6);
String data = "";
int dataLength = 0;
 
 
void setup() {
  // Start hardware serial for debugging via USB Serial Monitor
  Serial.begin(115200);
 
  // Start Software Serial.
  // 9600 baud is highly recommended for software-emulated serial reliability.
  mySerial.begin(9600);
 
  Serial.println("NodeMCU Software Serial Transmitter Initialized.");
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
 
void loop() {
  // Send data over the Software Serial port
  mySerial.println("Data from Node 1..111: anupam");
 
  // Print verification to the local Serial Monitor
  serialEvent();
 
  mySerial.flush();
  // Wait 2 seconds before sending again
  delay(2000);
}
 