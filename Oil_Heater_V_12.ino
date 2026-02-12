//---------------------------------------------------Version 12.00---------------------------------------------------
//Whats New
//Fixed burnt Oil volume accuracy
//Added Error Code
//Added Calibration Option
#include "config.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <ESP8266WiFiMulti.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <SmoothThermistor.h>
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32
#define OLED_RESET     -1
#define muxA D6
#define muxB D7
#define pump_relay D8
#define heater_relay D4
#define valve_relay D3
#define sensor A0
#define heater_state D0
#define main_switch D5
#define prog_version 12.00
AdafruitIO_Group *group = io.group("sensors");
AdafruitIO_Feed *master = io.feed("master");
AdafruitIO_Feed *jsonfeed = io.feed("jsonfeed");
AdafruitIO_Feed *espupdate = io.feed("espupdate");
//AdafruitIO_Feed *temp_threshold = io.feed("temp_threshold");
AdafruitIO_Feed *fuel = io.feed("fuel");
AdafruitIO_Feed *ifft = io.feed("ifft", "majd_shoekane");
SmoothThermistor ntc0(sensor,              // the analog pin to read from
                      ADC_SIZE_10_BIT, // the ADC size
                      12890,           // the nominal resistance
                      9910,           // the series resistance
                      3950,            // the beta coefficient of the thermistor
                      19,              // the temperature for nominal resistance
                      10);             // the number of samples to take for each measurement
SmoothThermistor ntc1(sensor,              // the analog pin to read from
                      ADC_SIZE_10_BIT, // the ADC size
                      12910,           // the nominal resistance
                      10940,           // the series resistance
                      3950,            // the beta coefficient of the thermistor
                      19,              // the temperature for nominal resistance
                      10);             // the number of samples to take for each measurement
SmoothThermistor ntc2(sensor,              // the analog pin to read from
                      ADC_SIZE_10_BIT, // the ADC size
                      11570,           // the nominal resistance
                      9990,           // the series resistance
                      3950,            // the beta coefficient of the thermistor
                      19,              // the temperature for nominal resistance
                      10);             // the number of samples to take for each measurement
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "europe.pool.ntp.org", 7200, 60000);
float t_com, t_sun, t_in;
bool Debug = false;
bool offline_mode, main;
int bedroom = 0 ;
bool stage_1 = false, stage_2 = false, stage_3 = false, global = false, oil_check = true, ignore_but = false, pressed = true, unpressed = true;
unsigned long previousMillis = 0;
int previousMillis_adafruit = 0;
int previousMillis_net = 0;
const long period_evaluate = 2000;
const long period_adafruit = 6000;
const long period_net = 30000;
float t_threshold, total_burned;;
int cap_1, cap_2, burned_sec;
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
void setup() {
  pinMode(valve_relay, OUTPUT);
  pinMode(pump_relay, OUTPUT);
  pinMode(heater_relay, OUTPUT);
  pinMode(muxA, OUTPUT);
  pinMode(muxB, OUTPUT);
  pinMode(main_switch, INPUT);
  pinMode(heater_state, INPUT);
  Serial.begin(115200);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.setTextColor(SSD1306_WHITE);
  display_icon();
  WiFi.disconnect();
  WiFi.mode(WIFI_STA);
  WiFi.begin("Espressif", "faster_internet!");
  int num_net = 0;
  while (WiFi.status() != WL_CONNECTED) {
    Serial.print(".");
    delay(500);
    num_net++;
    if (num_net == 70) {
      Serial.println("Offline Mode");
      break;
    }
  }
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  validate_internet();
  if (offline_mode) {
    display.clearDisplay();
    display.println("Offline Mode");
    display.display();
    delay(2000);
  }
  if (!offline_mode) {
    OTA();
    io.connect();
    master->onMessage(handlemaster);
    group->onMessage("tempcom", handlet_com);
    group->onMessage("tempsun", handlet_sun);
    group->onMessage("tempin", handlet_in);
    //temp_threshold->onMessage(handlet_thre);
    fuel->onMessage(handlefuel);
    Serial.println("Connecting Adafruit");
    timeClient.begin();
    num_net = 0;
    while (io.status() < AIO_CONNECTED) {
      delay(500);
      num_net++;
      if (num_net == 70) {
        Serial.println("Offline Mode");
        break;
      }
    }
    if (Debug)
      group->get();
    //temp_threshold->get();
    fuel->get();
  }
  display.clearDisplay();
  display.setCursor(0, 0);
  display.setTextSize(2);
  display.println("Ver ");
  display.setCursor(64, 0);
  display.println(prog_version);
  display.display();
  delay(1000);
  display.clearDisplay();
  display.setCursor(0, 0);
  display.setTextSize(1.5);
  display.println(io.statusText());
  display.display();
  delay(3000);
  display.clearDisplay();
  display.setTextSize(3);
  display.setCursor(20, 0);
  display.println("Ready");
  display.display();
  get_threshold ();
  ifft->save("System Started");
}
void loop() {
  ArduinoOTA.handle();
  unsigned long currentMillis = millis();
  if (global) {
    if (currentMillis - previousMillis >= period_evaluate) {
      previousMillis = currentMillis;
      if (!Debug)
        temp_get();
      interface();
      if (stage_1) {
        stage_1_func();
        Serial.println("Stage 1 Active");
      }
      if (stage_2 && t_sun >= t_threshold) {
        stage_2_func() ;
        Serial.println("Stage 2 Active");
      }
      if (stage_3 && t_sun >= t_threshold) {
        stage_3_func() ;
        Serial.println("Stage 3 Active");
      }
    }
    if (currentMillis - previousMillis_adafruit >= period_adafruit) {
      previousMillis_adafruit = currentMillis;
      if (!offline_mode && !Debug) {
        group->set("tempcom", t_com);
        group->set("tempsun", t_sun);
        group->set("tempin", t_in);
        if (digitalRead(heater_state) == HIGH)
          group->set("burner", 0);
        if (digitalRead(heater_state) == LOW)
          group->set("burner", 1);
        group->set("valvepos", digitalRead(valve_relay));
        group->save();
      }
    }
  }
  if (currentMillis - previousMillis_net >= period_net) {
    previousMillis_net = currentMillis;
    validate_internet();
  }
  if (!offline_mode)
    io.run();
  handle_button();
  calc_oil();
  timeClient.update();
}
