#include <Wire.h>
#include <SPI.h>

#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>

//if you need to read altitude,you need to know the sea level pressure
#define SEALEVELPRESSURE_HPA (1013.25)


Adafruit_BME280 bme;
Adafruit_BME280 bme2;



unsigned long delayTime;
void setup() {
  Serial.begin(115200);
  setupBME(bme, 0x77);
  // setupBME(bme2, 0x77);
}

void setupBME(Adafruit_BME280 bme, uint8_t address) {
  if (!bme.begin()) {
    Serial.println("Init Fail,Please Check your address or the wire you connected!!!");
    while (1)
      ;
  }
  Serial.println("Init Success");
  delayTime = 1000;
}

void loop() {
  Serial.print("first bme:");
  printValuesFromBME();

  // Serial.print("second bme:");
  // printValuesFromBME(bme2);

  delay(delayTime);
}

void printValuesFromBME() {
  Serial.print("temperature:");
  Serial.print(bme.readTemperature());
  Serial.print("*C   ");

  Serial.print("pressure:");
  Serial.print(bme.readPressure() / 100.0F);
  Serial.print("hPa   ");

  Serial.print("humidity:");
  Serial.print(bme.readHumidity());
  Serial.print("%   ");

  Serial.print("altitude:");
  Serial.print(bme.readAltitude(SEALEVELPRESSURE_HPA));
  Serial.println("m");
}