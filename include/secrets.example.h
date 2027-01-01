#pragma once
#define MQTT_HOST "your-deployment.emqxsl.com"
#define MQTT_PORT 8883
#define MQTT_DEVICE_USER "oilheater-device"
#define MQTT_DEVICE_PASS "change-me-device-password"
#define MQTT_DEVICE_ID "heater1"
#define MQTT_CLIENT_ID "oilheater-heater1-esp8266"

static const char MQTT_CA_CERT[] = R"PEM(-----BEGIN CERTIFICATE-----
REPLACE WITH CA CERTIFICATE DOWNLOADED FROM EMQX OVERVIEW PAGE
-----END CERTIFICATE-----
)PEM";
