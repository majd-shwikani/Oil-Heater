#ifndef MAIN_H
#define MAIN_H

#include <Arduino.h>
#include "config.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <ESP8266WiFiMulti.h>
#include <NTPClient.h>
#include <SmoothThermistor.h>

// Pins and Constants (from Oil_Heater_V_12.ino)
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

// Globals (extern declarations)
extern AdafruitIO_Group *group;
extern AdafruitIO_Feed *master;
extern AdafruitIO_Feed *jsonfeed;
extern AdafruitIO_Feed *espupdate;
extern AdafruitIO_Feed *fuel;
extern AdafruitIO_Feed *ifft;

extern SmoothThermistor ntc0;
extern SmoothThermistor ntc1;
extern SmoothThermistor ntc2;

extern WiFiUDP ntpUDP;
extern NTPClient timeClient;

extern float t_com, t_sun, t_in, t_threshold, total_burned;
extern bool Debug, offline_mode, main_state;
extern int bedroom;
extern bool stage_1, stage_2, stage_3, global, oil_check, ignore_but, pressed, unpressed;
extern unsigned long previousMillis;
extern int previousMillis_adafruit;
extern int previousMillis_net;
extern const long period_evaluate;
extern const long period_adafruit;
extern const long period_net;
extern int cap_1, cap_2, burned_sec;
extern Adafruit_SSD1306 display;

// Bitmaps
extern const unsigned char heater[] PROGMEM;
extern const unsigned char sun[] PROGMEM;
extern const unsigned char logo[] PROGMEM;

// Function Prototypes
void handlemaster(AdafruitIO_Data *data);
void handlet_com(AdafruitIO_Data *data);
void handlet_sun(AdafruitIO_Data *data);
void handlet_in(AdafruitIO_Data *data);
void handlet_thre(AdafruitIO_Data *data);
void handlefuel(AdafruitIO_Data *data);

void display_icon();

void selectChannel(int chnl);
void temp_get();
void stage_1_func();
void stage_2_func();
void stage_3_func();
void validate_internet();
void interface();
void calc_oil();
void get_total_burned();
String getdate();
String gettime();
void get_threshold();
void handle_button();

void OTA();

#endif
