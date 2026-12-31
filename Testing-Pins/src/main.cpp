#include <Arduino.h>
#include <U8g2lib.h>

#define VALVE_RELAY   D3
#define HEATER_RELAY  D4
#define PUMP_RELAY    D8
#define MAIN_SWITCH   D5

#define OLED_SCL D1
#define OLED_SDA D2

U8G2_SSD1306_128X32_UNIVISION_F_SW_I2C u8g2(U8G2_R0, OLED_SCL, OLED_SDA, U8X8_PIN_NONE);

unsigned long lastDraw = 0;
int animX = 0;

void drawScreen(bool buttonOn) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_5x7_tf);

  u8g2.drawStr(0, 7, buttonOn ? "BUTTON: ON" : "BUTTON: OFF");
  u8g2.drawStr(64, 7, "HEATER: OFF");

  bool valveOn = digitalRead(VALVE_RELAY) == HIGH;
  bool pumpOn  = digitalRead(PUMP_RELAY) == HIGH;

  u8g2.drawStr(0, 16, valveOn ? "VALVE: ON " : "VALVE: OFF");
  u8g2.drawStr(64, 16, pumpOn ? "PUMP: ON " : "PUMP: OFF");

  u8g2.drawFrame(0, 22, 128, 10);
  u8g2.drawBox(animX, 24, 8, 6);

  u8g2.sendBuffer();
}

void setup() {
  digitalWrite(HEATER_RELAY, LOW);
  digitalWrite(VALVE_RELAY, LOW);
  digitalWrite(PUMP_RELAY, LOW);

  pinMode(HEATER_RELAY, OUTPUT);
  pinMode(VALVE_RELAY, OUTPUT);
  pinMode(PUMP_RELAY, OUTPUT);

  pinMode(MAIN_SWITCH, INPUT);

  u8g2.begin();
  u8g2.setFont(u8g2_font_5x7_tf);
  u8g2.clearBuffer();
  u8g2.drawStr(16, 12, "PIN TEST");
  u8g2.drawStr(8, 24, "Heater locked off");
  u8g2.sendBuffer();
  delay(1000);
}

void loop() {
  digitalWrite(HEATER_RELAY, LOW);

  bool buttonOn = digitalRead(MAIN_SWITCH) == HIGH;

  if (buttonOn) {
    digitalWrite(VALVE_RELAY, HIGH);
    digitalWrite(PUMP_RELAY, LOW);
  } else {
    digitalWrite(VALVE_RELAY, LOW);
    digitalWrite(PUMP_RELAY, HIGH);
  }

  unsigned long now = millis();
  if (now - lastDraw >= 50) {
    lastDraw = now;
    animX = (animX + 4) % 120;
    drawScreen(buttonOn);
  }
}
