#pragma once
#define MQTT_HOST "your-deployment.emqxsl.com"
#define MQTT_PORT 8883
#define MQTT_DEVICE_USER "oilheater-device"
#define MQTT_DEVICE_PASS "change-me-device-password"
#define MQTT_DEVICE_ID "heater1"
#define MQTT_CLIENT_ID "oilheater-heater1-esp8266"

// Optional password for local LAN OTA (ArduinoOTA). Leave undefined/empty to
// allow LAN flashing without authentication. If set, add the same password to
// the d1_mini_ota env in platformio.ini: upload_flags = --auth=<password>
// #define LOCAL_OTA_PASSWORD "change-me-lan-ota-password"

static const char MQTT_CA_CERT[] = R"PEM(-----BEGIN CERTIFICATE-----
REPLACE WITH CA CERTIFICATE DOWNLOADED FROM EMQX OVERVIEW PAGE
-----END CERTIFICATE-----
)PEM";
