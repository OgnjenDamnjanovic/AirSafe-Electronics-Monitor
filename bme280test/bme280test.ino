#include <DS3231.h>
#include <Ethernet.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <SPI.h>
#include "LCD_Driver.h"
#include "GUI_Paint.h"
#include "image.h"
#include <PubSubClient.h>
#include "pitches.h"
#include <EEPROM.h>


#define SEALEVELPRESSURE_HPA (1013.25)
#define REED_SENSOR 2
#define DEV_CS_PIN 45
#define DEV_DC_PIN 33
#define DEV_RST_PIN 37
#define DEV_BL_PIN 41
#define BUZZER_PIN 31


const int iled = 14;  //drive the led of sensor
const int vout = A8;  //analog input



struct BmeValues {
  float temperature;
  float pressure;
  float humidityR;
  float humidityA;
  float altitude;
};


// Set the static IP address to use if the DHCP fails to assign
IPAddress ip(192, 168, 0, 177);
IPAddress myDns(192, 168, 0, 1);
byte mac[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0xED };


EthernetClient client;
PubSubClient mqttClient(client);

Adafruit_BME280 bme2;
DS3231 rtc(SDA, SCL);
Time t;
volatile bool shouldPlaySound = true;

int backlight;
bool hasBrightnessChanged = true;

//INTERRUPTS
void increaseBrightness() {
  Serial.println("increaseBrightness");
  static unsigned long plus_last_interrupt_time = 0;
  unsigned long interrupt_time = millis();
  if (interrupt_time - plus_last_interrupt_time > 200) {
    if (backlight < 100) {
      hasBrightnessChanged = true;
      backlight = backlight + 25;
      Serial.print("upisujem ");
      Serial.println(backlight);
      EEPROM.put(0, backlight);
    }
  }
  plus_last_interrupt_time = interrupt_time;
}

void decreaseBrightness() {
  Serial.println("decreaseBrightness");
  static unsigned long minus_last_interrupt_time = 0;
  unsigned long interrupt_time = millis();
  if (interrupt_time - minus_last_interrupt_time > 200) {
    if (backlight > 25) {
      hasBrightnessChanged = true;
      backlight = backlight - 25;
      Serial.print("upisujem ");
      Serial.println(backlight);
      EEPROM.put(0, backlight);
    }
  }
  minus_last_interrupt_time = interrupt_time;
}

void stopSoundSignal() {
  shouldPlaySound = false;
}

void setup() {
  Serial.begin(115200);
  pinMode(REED_SENSOR, INPUT_PULLUP);
  pinMode(3, INPUT_PULLUP);
  pinMode(19, INPUT_PULLUP);
  pinMode(18, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(iled, OUTPUT);

  attachInterrupt(digitalPinToInterrupt(REED_SENSOR), drawLidIndicator, CHANGE);
  attachInterrupt(digitalPinToInterrupt(18), decreaseBrightness, FALLING);
  attachInterrupt(digitalPinToInterrupt(3), increaseBrightness, FALLING);
  attachInterrupt(digitalPinToInterrupt(19), stopSoundSignal, FALLING);

  setupBME(&bme2, 0x77);
  rtc.begin();
  Config_Init();
  LCD_Init();
  LCD_SetBacklight(100);
  LCD_Clear(BLACK);

  EEPROM.get(0, backlight);
  digitalWrite(iled, LOW);

  if (Ethernet.begin(mac) == 0) {
    Serial.println("Failed to configure Ethernet using DHCP");
    Ethernet.begin(mac, ip, myDns);
  } else {
    Serial.print("  DHCP assigned IP ");
    Serial.println(Ethernet.localIP());
  }
  delay(3000);
  mqttClient.setServer("broker.hivemq.com", 1883);
  mqttClient.connect("Ognjen Nignite");
}

bool first_loop = true;

void loop() {
  if (hasBrightnessChanged) {
    hasBrightnessChanged = false;
    drawLidIndicator();
  }
  updateDisplayAndSendData();
  if (first_loop) {
    first_loop = false;
    Paint_DrawImage(gImage_100, 35, 140, 220, 70); // dont need to draw image every time, too early to draw it in setup
  }
}

BmeValues readBMEValues(Adafruit_BME280* bmeT) {
  BmeValues v;
  v.temperature = bmeT->readTemperature() - 1.5; // calibration
  v.pressure = bmeT->readPressure() / 100.0F;
  v.humidityR = bmeT->readHumidity();
  v.altitude = bmeT->readAltitude(SEALEVELPRESSURE_HPA);
  v.humidityA = absoluteHumidity_gm3(v.temperature, v.humidityR);
  return v;
}

void updateDisplayAndSendData() {
  BmeValues bmeValues = readBMEValues(&bme2);
  float density = readDust();

  Paint_NewImage(LCD_WIDTH, LCD_HEIGHT, 90, BLACK);
  String text = "Dust: " + String(density) + (density > 10 ? "ug/m3" : "ug/m3 ");
  UWORD color = (density > 60) ? RED : (density > 30 ? YELLOW : WHITE);
  Paint_DrawString_EN(25, 30, text.c_str(), &Font20, BLACK, blendColor(color));
  text = "Temp: " + String((int)bmeValues.temperature) + " C ";
  Paint_DrawString_EN(25, 60, text.c_str(), &Font20, BLACK, blendColor(WHITE));
  text = "Hum: " + String(bmeValues.humidityA) + "g/m3  ";
  Paint_DrawString_EN(25, 90, text.c_str(), &Font20, BLACK, blendColor(WHITE));
  text = "Pressure: " + String((int)bmeValues.pressure) + "hPa";
  Paint_DrawString_EN(25, 120, text.c_str(), &Font20, BLACK, blendColor(WHITE));
  Paint_DrawString_EN(115, 165, "NIGNITE", &Font20, BLACK, blendColor(WHITE));
  publishToMQTT(bmeValues, density);

  if (density > 60 && shouldPlaySound) {
    playWarningSound();
  } else {
    delay(1000);// for even distribution of sensor data
  }
}

void publishToMQTT(BmeValues bmeValues, float density) {
  if (!client.connected()) {
    reconnect();
  }
  mqttClient.loop(); // has to be inside loop (even nested in some function) per manufacturer
  String text = String(rtc.getUnixTime(rtc.getTime())) + "," + String(density) + "," + String((int)bmeValues.temperature) + "," + String(bmeValues.humidityA) + "," + String((int)bmeValues.pressure) + "," + String(digitalRead(REED_SENSOR));
  mqttClient.publish("test/nignite-o", text.c_str());
}

void drawLidIndicator() {
  bool sensorState = digitalRead(REED_SENSOR);
  Paint_NewImage(LCD_WIDTH, LCD_HEIGHT, 90, BLACK);
  Paint_DrawLine(20, 20, 20, 220, sensorState ? blendColor(WHITE) : BLACK, DOT_PIXEL_2X2, LINE_STYLE_SOLID);
  Paint_DrawLine(20, 20, 260, 20, sensorState ? blendColor(WHITE) : BLACK, DOT_PIXEL_2X2, LINE_STYLE_SOLID);
  Paint_DrawLine(20, 220, 260, 220, sensorState ? blendColor(WHITE) : BLACK, DOT_PIXEL_2X2, LINE_STYLE_SOLID);
  Paint_DrawLine(260, 20, 260, 220, sensorState ? blendColor(WHITE) : BLACK, DOT_PIXEL_2X2, LINE_STYLE_SOLID);
}

//MISC

void reconnect() {
  while (!mqttClient.connected()) {
    if (mqttClient.connect("ArduinoClient123")) {
    } else {
      delay(2000);
    }
  }
}

void setupBME(Adafruit_BME280* bmeT, uint8_t address) {
  if (!bmeT->begin(address)) {
    Serial.println("Init Fail,Please Check your address or the wire you connected!!!");
    while (1)
      ;
  }
}

double absoluteHumidity_gm3(double T_C, double RH_percent) {// sensor reads relative one, absolute one is better since system is meant to operate in environment of changing temperature
  double T_K = T_C + 273.15;
  double e_s = 6.112 * exp((17.62 * T_C) / (243.12 + T_C));  // hPa
  double e = (RH_percent / 100.0) * e_s;                     // hPa
  double AH = 216.7 * e / T_K;                               // g/m3
  return AH;
}

uint16_t blendColor(uint16_t fg) { // display doesnt support changing brightness, so I fake it
  uint8_t fg_r = (fg >> 11) & 0x1F;
  uint8_t fg_g = (fg >> 5) & 0x3F;
  uint8_t fg_b = fg & 0x1F;

  uint8_t bg_r = (0x0000 >> 11) & 0x1F;
  uint8_t bg_g = (0x0000 >> 5) & 0x3F;
  uint8_t bg_b = 0x0000 & 0x1F;

  float bl = backlight / 100.0f;

  // Blend po komponentama
  uint8_t r = fg_r * bl + bg_r * (1 - bl);
  uint8_t g = fg_g * bl + bg_g * (1 - bl);
  uint8_t b = fg_b * bl + bg_b * (1 - bl);

  // Vrati u RGB565 format
  return (r << 11) | (g << 5) | b;
}

void playWarningSound() {
  int melody[] = {
    NOTE_E5, NOTE_E5, NOTE_E5,
    NOTE_E5, NOTE_E5, NOTE_E5,
    NOTE_E5, NOTE_G5, NOTE_C5, NOTE_D5,
    NOTE_E5,
    NOTE_F5, NOTE_F5, NOTE_F5, NOTE_F5,
    NOTE_F5, NOTE_E5, NOTE_E5, NOTE_E5, NOTE_E5,
    NOTE_E5, NOTE_D5, NOTE_D5, NOTE_E5,
    NOTE_D5, NOTE_G5
  };

  int durations[] = {
    8, 8, 4,
    8, 8, 4,
    8, 8, 8, 8,
    2,
    8, 8, 8, 8,
    8, 8, 8, 16, 16,
    8, 8, 8, 8,
    4, 4
  };

  int size = sizeof(durations) / sizeof(int);

  for (int note = 0; note < size; note++) {
    if (!shouldPlaySound) {
      noTone(BUZZER_PIN);
      return;
    }
    int duration = 1000 / durations[note];
    tone(BUZZER_PIN, melody[note], duration);
    int pauseBetweenNotes = duration * 1.30;
    delay(pauseBetweenNotes);
    noTone(BUZZER_PIN);
  }
}

#define COV_RATIO 0.2        //ug/mmm / mv
#define NO_DUST_VOLTAGE 400  //mv
#define SYS_VOLTAGE 4800

float FilterFloat(float m) { // calculates average over last 10 values
  static bool initialized = false;
  static float _buff[10];
  static int index = 0;
  static float sum = 0;
  const int _buff_size = 10;

  if (!initialized) {
    initialized = true;
    for (int i = 0; i < _buff_size; i++) {
      _buff[i] = m;
      sum += m;
    }
    index = _buff_size - 1;
    return m;
  } else {
    index = (index + 1) % _buff_size;
    sum -= _buff[index];
    _buff[index] = m;
    sum += m;

    return sum / _buff_size;
  }
}

float readDust() {
  float density;
  digitalWrite(iled, HIGH);
  delayMicroseconds(280);         //protocol
  float adcvalue = analogRead(vout);
  digitalWrite(iled, LOW);

  adcvalue = FilterFloat(adcvalue);
  float voltage = (SYS_VOLTAGE / 1024.0) * adcvalue * 4.5;
  if (voltage >= NO_DUST_VOLTAGE) {
    voltage -= NO_DUST_VOLTAGE;
    density = voltage * COV_RATIO;
  } else
    density = 0;

  if (density < 3) {
    density = 3.0 + random(0, 10000) / 10000.0 * 5.0;      // sensor is bad for low amount of particles
    // Serial.println("fff");
  }
  if (density > 100) {
    density = 99; // display is small
  }
  return density;
}