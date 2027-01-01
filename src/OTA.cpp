#include "main.h"

void OTA() {
  if (WiFi.status() != WL_CONNECTED) return;
  Log.println("Initializing OTA...");
  ArduinoOTA.onStart([]() {
    String type;
    if (ArduinoOTA.getCommand() == U_FLASH) {
      type = "sketch";
    } else { // U_FS
      type = "filesystem";
    }

    // NOTE: if updating FS this would be the place to unmount FS using FS.end()
    Log.println("Start updating " + type);
  });
  ArduinoOTA.onEnd([]() {
    Log.println("\nEnd");
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Log.printf("Progress: %u%%\r", (progress / (total / 100)));
  });
  ArduinoOTA.onError([](ota_error_t error) {
    Log.printf("Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) {
      Log.println("Auth Failed");
    } else if (error == OTA_BEGIN_ERROR) {
      Log.println("Begin Failed");
    } else if (error == OTA_CONNECT_ERROR) {
      Log.println("Connect Failed");
    } else if (error == OTA_RECEIVE_ERROR) {
      Log.println("Receive Failed");
    } else if (error == OTA_END_ERROR) {
      Log.println("End Failed");
    }
  });
  ArduinoOTA.begin();
  Log.println("Ready");
  Log.print("IP address: ");
  Log.println(WiFi.localIP());
}
