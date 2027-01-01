#include "main.h"
#include "hardware.h"
#include "sim.h"
#include <Updater.h>
#include <string.h>

// Local (LAN) OTA server using ArduinoOTA. It is always available whenever
// the device is connected to WiFi, independently of the internet/MQTT state.

static bool localOtaRunning = false;
static bool localOtaStarted = false;
static int lastProgressPct = -1;

static void showOtaScreen(const char* line1, const char* line2) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println(line1);
  display.setCursor(0, 12);
  display.println(line2);
  display.display();
}

static void restoreDisplayAfterOtaFailure() {
  if (simIsActive()) {
    showOtaScreen("SIMULATION ON", "Outputs OFF");
    return;
  }
  if (global) {
    interface();
    return;
  }
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(3);
  display.setCursor(20, 0);
  display.println("Ready");
  display.display();
}

// Flashing ignores every heater state: always switch all outputs off and
// clear the control state before writing to flash.
static void stopHeaterForFlash() {
  hwRelaysAllOff();
  global = false;
  stage_1 = false;
  stage_2 = false;
  stage_3 = false;
}

static void configureLocalOta() {
  ArduinoOTA.setHostname(MDNS_HOSTNAME);
#ifdef LOCAL_OTA_PASSWORD
  if (strlen(LOCAL_OTA_PASSWORD) > 0) {
    ArduinoOTA.setPassword(LOCAL_OTA_PASSWORD);
  }
#endif

  ArduinoOTA.onStart([]() {
    if (otaRemoteActive()) {
      Log.println("LAN OTA refused: MQTT OTA active");
      Update.end(false);
      return;
    }
    localOtaRunning = true;
    lastProgressPct = -1;
    stopHeaterForFlash();
    showOtaScreen("OTA Update", "Do not power off");
    Log.print("LAN OTA start: ");
    Log.println(ArduinoOTA.getCommand() == U_FLASH ? "sketch" : "filesystem");
    cloudPauseForLocalOta();
    otaRtcMarkerWrite();
    cloudMarkStateDirty();
  });

  ArduinoOTA.onEnd([]() {
    Log.println("");
    Log.println("LAN OTA complete, restarting");
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    if (total == 0) return;
    int pct = (int)((progress * 100UL) / total);
    if (lastProgressPct >= 0 && pct < lastProgressPct + 10 && pct < 100) return;
    lastProgressPct = pct;
    char buf[24];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    showOtaScreen("OTA Update", buf);
    Log.print("LAN OTA progress: ");
    Log.println(buf);
  });

  ArduinoOTA.onError([](ota_error_t error) {
    bool wasRunning = localOtaRunning;
    localOtaRunning = false;
    Log.print("LAN OTA error: ");
    if (error == OTA_AUTH_ERROR) Log.println("auth failed");
    else if (error == OTA_BEGIN_ERROR) Log.println("begin failed");
    else if (error == OTA_CONNECT_ERROR) Log.println("connect failed");
    else if (error == OTA_RECEIVE_ERROR) Log.println("receive failed");
    else if (error == OTA_END_ERROR) Log.println("end failed");
    else Log.println("unknown");
    if (wasRunning) {
      otaRtcMarkerClear();
      cloudResumeAfterLocalOta();
      cloudMarkStateDirty();
      restoreDisplayAfterOtaFailure();
    }
  });
}

void ensureLocalOta() {
  if (localOtaStarted) return;
  if (WiFi.status() != WL_CONNECTED) return;
  configureLocalOta();
  ArduinoOTA.begin();
  localOtaStarted = true;
  Log.println("LAN OTA ready");
  Log.print("LAN OTA host: ");
  Log.print(MDNS_HOSTNAME);
  Log.println(".local");
  Log.print("IP address: ");
  Log.println(WiFi.localIP());
}

bool localOtaActive() {
  return localOtaRunning;
}

bool otaAnyActive() {
  return localOtaRunning || otaRemoteActive();
}
