#include "main.h"
#include "hardware.h"
#include "sim.h"
#include <ESP8266mDNS.h>
#include <time.h>

SmoothThermistor ntc0(sensor,
                      ADC_SIZE_10_BIT,
                      12890,
                      9910,
                      3950,
                      19,
                      10);
SmoothThermistor ntc1(sensor,
                      ADC_SIZE_10_BIT,
                      12910,
                      10940,
                      3950,
                      19,
                      10);
SmoothThermistor ntc2(sensor,
                      ADC_SIZE_10_BIT,
                      11570,
                      9990,
                      3950,
                      19,
                      10);
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "europe.pool.ntp.org", 7200, 60000);
float t_com, t_sun, t_in;
bool Debug = false;
bool offline_mode;
int bedroom = 0;
bool stage_1 = false, stage_2 = false, stage_3 = false, global = false, oil_check = true, ignore_but = false, pressed = true, unpressed = true;
unsigned long previousMillis = 0;
int previousMillis_net = 0;
const long period_evaluate = 2000;
const long period_net = 30000;
float t_threshold, total_burned;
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
  Log.begin(115200);
  delay(10);
  Log.println("\n\n---------------------------------");
  Log.println("System Booting...");
  Log.println("---------------------------------");
  simBegin();
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.setTextColor(SSD1306_WHITE);
  display_icon();

  wifiPortalBegin();
  if (wifiPortalActive()) {
    offline_mode = true;
    hwRelaysAllOff();
    display.clearDisplay();
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.println("WiFi Setup");
    display.println("Oil Heater");
    display.println("192.168.4.1");
    display.println("oil-heater.local");
    display.display();
    hwRelaysAllOff();
    return;
  }

  validate_internet();
  if (WiFi.status() == WL_CONNECTED) {
    if (!MDNS.begin(MDNS_HOSTNAME)) {
      Log.println("mDNS start failed");
    }
  }

  configTime(0, 0, "europe.pool.ntp.org");
  unsigned long timeStart = millis();
  while (time(nullptr) < 1600000000 && millis() - timeStart < 10000UL) {
    delay(200);
  }
  if (time(nullptr) >= 1600000000) {
    Log.println("Time synced");
  } else {
    Log.println("Time sync failed, continuing");
  }
  timeClient.begin();
  timeClient.update();

  if (offline_mode) {
    display.clearDisplay();
    display.println("Offline Mode");
    display.display();
    delay(2000);
  }

  ensureLocalOta();

  cloudSetup();
  cloudPublishEvent("System Started");

  char oldVersion[16];
  if (otaRemoteReadBootResult(oldVersion, sizeof(oldVersion))) {
    char currentVersion[16];
    snprintf(currentVersion, sizeof(currentVersion), "%.2f", (double)prog_version);
    char msg[80];
    if (strcmp(oldVersion, currentVersion) != 0) {
      snprintf(msg, sizeof(msg), "Firmware Updated To %s", currentVersion);
    } else {
      snprintf(msg, sizeof(msg), "OTA Finished (version unchanged)");
    }
    cloudPublishEvent(msg);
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
  display.setTextSize(1);
  display.println(offline_mode ? "Offline" : "WiFi OK");
  display.display();
  delay(3000);
  display.clearDisplay();
  display.setTextSize(3);
  display.setCursor(20, 0);
  display.println("Ready");
  display.display();
  get_threshold();
}

void loop() {
  if (wifiPortalActive()) {
    wifiPortalLoop();
    wifiResetButtonLoop();
    hwRelaysAllOff();
    return;
  }

  ensureLocalOta();
  // One flash at a time: LAN OTA is only served while no MQTT OTA is active.
  if (!otaRemoteActive()) {
    ArduinoOTA.handle();
  }
  MDNS.update();
  wifiResetButtonLoop();

  if (simTakeThresholdRecalc()) {
    temp_get();
    get_threshold();
  }

  unsigned long currentMillis = millis();
  if (!otaAnyActive()) {
    if (global) {
      if (currentMillis - previousMillis >= period_evaluate) {
        previousMillis = currentMillis;
        if (!Debug)
          temp_get();
        interface();
        if (stage_1) {
          stage_1_func();
          Log.println("Stage 1 Active");
        }
        if (stage_2 && t_sun >= t_threshold) {
          stage_2_func();
          Log.println("Stage 2 Active");
        }
        if (stage_3 && t_sun >= t_threshold) {
          stage_3_func();
          Log.println("Stage 3 Active");
        }
      }
    }
    handle_button();
  }

  if (currentMillis - previousMillis_net >= period_net) {
    previousMillis_net = currentMillis;
    validate_internet();
  }
  calc_oil();
  timeClient.update();
  cloudLoop();
}
