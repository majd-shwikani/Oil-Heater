#include "main.h"
#include "hardware.h"
#include "sim.h"
#include <WiFiClientSecure.h>
#include <WiFiClient.h>
#include <PubSubClient.h>
#include <ctype.h>

static WiFiClientSecure mqttTlsClient;
static BearSSL::X509List caCertList(MQTT_CA_CERT);
static PubSubClient mqttClient(mqttTlsClient);

static String baseTopic;
static String topicCmd;
static String topicLogCmd;
static String topicState;
static String topicEvents;
static String topicStatus;
static String topicHeartbeat;
static String topicLog;
static String topicOta;
static String topicOtaStatus;
static String topicSim;

static char eventTimes[EVENT_RING_SIZE][24];
static char eventMsgs[EVENT_RING_SIZE][80];
static int eventCount = 0;
static bool eventsDirty = false;

static bool stateDirty = true;
static unsigned long lastStatePublish = 0;
static unsigned long lastDirtyPublish = 0;
static unsigned long lastHeartbeatPublish = 0;
static unsigned long lastMqttAttempt = 0;

static bool logStreaming = false;
static bool cloudPaused = false;
static unsigned long lastLogKeepAlive = 0;
static unsigned long lastLogFlush = 0;

static char stateJson[1024];
static char eventsJson[768];
static char heartbeatJson[128];
static char logChunk[MQTT_LOG_CHUNK_SIZE];

static void jsonEscape(char* dst, size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  size_t o = 0;
  for (const char* p = src; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') {
      if (o + 2 >= dstSize) break;
      dst[o++] = '\\';
      dst[o++] = (char)c;
    } else if (c == '\n' || c == '\r' || c == '\t') {
      if (o + 2 >= dstSize) break;
      dst[o++] = '\\';
      dst[o++] = (c == '\n') ? 'n' : ((c == '\r') ? 'r' : 't');
    } else if (c < 0x20) {
      if (o + 6 >= dstSize) break;
      snprintf(dst + o, dstSize - o, "\\u%04x", c);
      o += 6;
    } else {
      if (o + 1 >= dstSize) break;
      dst[o++] = (char)c;
    }
  }
  dst[o] = '\0';
}

static bool publishState() {
  IPAddress ip = WiFi.localIP();
  int n = snprintf(stateJson, sizeof(stateJson),
                   "{\"fw\":\"%.2f\",\"uptime\":%lu,\"rssi\":%d,\"ip\":\"%u.%u.%u.%u\",\"host\":\"%s\","
                   "\"t_com\":%.2f,\"t_sun\":%.2f,\"t_in\":%.2f,\"t_threshold\":%.2f,\"total_burned\":%.2f,"
                   "\"stage_1\":%s,\"stage_2\":%s,\"stage_3\":%s,\"global\":%s,\"bedroom\":%d,\"debug\":%s,"
                   "\"pump\":%d,\"heater\":%d,\"valve\":%d,\"burner\":%d,"
                   "\"sim\":%s,\"sim_button\":%d}",
                   (double)prog_version, (unsigned long)(millis() / 1000), WiFi.RSSI(),
                   ip[0], ip[1], ip[2], ip[3], MDNS_HOSTNAME ".local",
                   (double)t_com, (double)t_sun, (double)t_in, (double)t_threshold, (double)total_burned,
                   stage_1 ? "true" : "false", stage_2 ? "true" : "false", stage_3 ? "true" : "false",
                   global ? "true" : "false", bedroom, Debug ? "true" : "false",
                   hwRelayRead(pump_relay) ? 1 : 0, hwRelayRead(heater_relay) ? 1 : 0,
                   hwRelayRead(valve_relay) ? 1 : 0, hwBurnerOn() ? 1 : 0,
                   simIsActive() ? "true" : "false", simButtonOn() ? 1 : 0);
  if (n <= 0 || n >= (int)sizeof(stateJson)) return false;
  return mqttClient.publish(topicState.c_str(), (const uint8_t*)stateJson, (unsigned int)n, true);
}

static bool publishEvents() {
  int w = snprintf(eventsJson, sizeof(eventsJson), "{\"events\":[");
  if (w <= 0) return false;
  size_t pos = (size_t)w;
  for (int i = 0; i < eventCount; i++) {
    char tEsc[48];
    char mEsc[160];
    jsonEscape(tEsc, sizeof(tEsc), eventTimes[i]);
    jsonEscape(mEsc, sizeof(mEsc), eventMsgs[i]);
    int need = snprintf(NULL, 0, "%s{\"t\":\"%s\",\"m\":\"%s\"}", i > 0 ? "," : "", tEsc, mEsc);
    if (need <= 0 || pos + (size_t)need + 2 >= sizeof(eventsJson)) break;
    pos += (size_t)snprintf(eventsJson + pos, sizeof(eventsJson) - pos,
                            "%s{\"t\":\"%s\",\"m\":\"%s\"}", i > 0 ? "," : "", tEsc, mEsc);
  }
  snprintf(eventsJson + pos, sizeof(eventsJson) - pos, "]}");
  bool ok = mqttClient.publish(topicEvents.c_str(), (const uint8_t*)eventsJson,
                               (unsigned int)strlen(eventsJson), true);
  if (ok) eventsDirty = false;
  return ok;
}

static bool publishHeartbeat() {
  int n = snprintf(heartbeatJson, sizeof(heartbeatJson),
                   "{\"uptime\":%lu,\"rssi\":%d,\"fw\":\"%.2f\",\"host\":\"%s\"}",
                   (unsigned long)(millis() / 1000), WiFi.RSSI(), (double)prog_version,
                   MDNS_HOSTNAME ".local");
  if (n <= 0 || n >= (int)sizeof(heartbeatJson)) return false;
  bool ok = mqttClient.publish(topicHeartbeat.c_str(), (const uint8_t*)heartbeatJson,
                               (unsigned int)n, false);
  if (ok) lastHeartbeatPublish = millis();
  return ok;
}

static void fillEvent(int idx, const String& msg) {
  String ts = getdate();
  ts += " ";
  ts += timeClient.getFormattedTime();
  strncpy(eventTimes[idx], ts.c_str(), sizeof(eventTimes[idx]) - 1);
  eventTimes[idx][sizeof(eventTimes[idx]) - 1] = '\0';
  strncpy(eventMsgs[idx], msg.c_str(), sizeof(eventMsgs[idx]) - 1);
  eventMsgs[idx][sizeof(eventMsgs[idx]) - 1] = '\0';
}

static void addEventToRing(const String& msg) {
  if (eventCount < EVENT_RING_SIZE) {
    fillEvent(eventCount, msg);
    eventCount++;
  } else {
    for (int i = 1; i < EVENT_RING_SIZE; i++) {
      memcpy(eventTimes[i - 1], eventTimes[i], sizeof(eventTimes[i]));
      memcpy(eventMsgs[i - 1], eventMsgs[i], sizeof(eventMsgs[i]));
    }
    fillEvent(EVENT_RING_SIZE - 1, msg);
  }
  eventsDirty = true;
}

void cloudPublishEvent(const String& msg) {
  addEventToRing(msg);
  if (mqttClient.connected()) {
    publishEvents();
  }
}

void cloudMarkStateDirty() {
  stateDirty = true;
}

bool cloudConnected() {
  return mqttClient.connected();
}

// Called when a LAN OTA starts: drop the TLS session to free RAM and stop all
// cloud traffic until the device reboots or the LAN update fails.
void cloudPauseForLocalOta() {
  cloudPaused = true;
  logStreaming = false;
  if (mqttClient.connected()) {
    mqttClient.disconnect();
  }
}

void cloudResumeAfterLocalOta() {
  cloudPaused = false;
  logStreaming = false;
  lastMqttAttempt = millis() - MQTT_RECONNECT_INTERVAL_MS;
  stateDirty = true;
  eventsDirty = true;
  lastStatePublish = 0;
  lastDirtyPublish = 0;
}

// Short blocking TCP reachability probe so an unreachable broker/internet does
// not freeze the main loop (and LAN OTA) for a full TLS handshake timeout.
static bool mqttBrokerReachable() {
  IPAddress brokerIp;
  if (!WiFi.hostByName(MQTT_HOST, brokerIp, MQTT_PROBE_TIMEOUT_MS)) {
    return false;
  }
  WiFiClient probe;
  probe.setTimeout(MQTT_PROBE_TIMEOUT_MS);
  if (!probe.connect(brokerIp, MQTT_PORT)) {
    return false;
  }
  probe.stop();
  return true;
}

void cloudPublishOtaStatus(const char* status) {
  if (!status || !mqttClient.connected()) return;
  size_t len = strlen(status);
  if (len > 63) len = 63;
  mqttClient.publish(topicOtaStatus.c_str(), (const uint8_t*)status, (unsigned int)len, false);
  Serial.print("[cloud] OTA status: ");
  Serial.println(status);
}

static void cloudHandleCommand(const String& cmd) {
  Log.print("MQTT Command: ");
  Log.println(cmd);

  if (cmd == "ON") {
    global = true;
    stage_1 = true;
    stage_3 = false;
    ignore_but = true;
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    cloudPublishEvent("Turned On By Cloud");
    Log.println("Recived System on");
  }
  if (cmd == "OFF") {
    stage_1 = false;
    stage_2 = false;
    stage_3 = true;
    ignore_but = true;
    Log.println("Received System Off");
    cloudPublishEvent("Received System Off");
  }
  if (cmd == "FSHUT") {
    global = false;
    stage_1 = false;
    stage_2 = false;
    stage_3 = false;
    ignore_but = true;
    hwRelayWrite(valve_relay, LOW);
    hwRelayWrite(heater_relay, LOW);
    hwRelayWrite(pump_relay, LOW);
    display.clearDisplay();
    display.setTextSize(2);
    display.setCursor(0, 0);
    display.println("Force ShutDown");
    display.display();
  }
  if (cmd == "SOL ON") {
    hwRelayWrite(pump_relay, HIGH);
    global = true;
    stage_2 = false;
    ignore_but = true;
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    cloudPublishEvent("Pump On");
  }
  if (cmd == "SOL OFF") {
    hwRelayWrite(pump_relay, LOW);
    global = false;
    ignore_but = true;
    display.clearDisplay();
    display.setTextSize(3);
    display.setCursor(20, 0);
    display.println("Ready");
    display.display();
    cloudPublishEvent("Pump Off");
  }
  if (cmd == "SHOW TEMP") {
    global = true;
  }
  if (cmd == "3") {
    bedroom = 1;
    stage_3 = true;
  }
  if (cmd == "Display On") {
    display.ssd1306_command(SSD1306_DISPLAYON);
  }
  if (cmd == "Display Off") {
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  }
  if (cmd == "Debug On") {
    Debug = true;
  }
  if (cmd == "Debug Off") {
    Debug = false;
  }
  if (cmd == "UP") {
    hwRelayWrite(valve_relay, LOW);
  }
  if (cmd == "DOWN") {
    hwRelayWrite(valve_relay, HIGH);
  }
  if (cmd == "reboot") {
    ESP.restart();
  }
  if (cmd == "ON" || cmd == "OFF" || cmd == "FSHUT" || cmd == "SOL ON" || cmd == "SOL OFF" ||
      cmd == "SHOW TEMP" || cmd == "3" || cmd == "Display On" || cmd == "Display Off" ||
      cmd == "Debug On" || cmd == "Debug Off" || cmd == "UP" || cmd == "DOWN") {
    cloudMarkStateDirty();
  } else {
    Log.print("Unknown MQTT Command: ");
    Log.println(cmd);
  }
}

static void mqttCallback(char* topic, byte* payload, unsigned int length) {
  if (topicOta.equals(topic)) {
    if (localOtaActive()) return;
    otaRemoteHandlePacket(payload, length);
    return;
  }
  if (topicSim.equals(topic)) {
    simHandlePacket(payload, length);
    return;
  }
  if (length >= 64) return;
  char buf[64];
  memcpy(buf, payload, length);
  buf[length] = '\0';
  while (length > 0 && isspace((unsigned char)buf[length - 1])) {
    buf[--length] = '\0';
  }
  if (topicCmd.equals(topic)) {
    if (!otaRemoteActive()) {
      cloudHandleCommand(String(buf));
    }
  } else if (topicLogCmd.equals(topic)) {
    if (otaRemoteActive()) return;
    if (strcmp(buf, "ON") == 0) {
      logStreaming = true;
      lastLogKeepAlive = millis();
      lastLogFlush = 0;
    } else if (strcmp(buf, "OFF") == 0) {
      logStreaming = false;
    }
  }
}

static bool connectMqtt() {
  Serial.print("[cloud] Connecting MQTT...");
  bool ok = mqttClient.connect(MQTT_CLIENT_ID, MQTT_DEVICE_USER, MQTT_DEVICE_PASS,
                               topicStatus.c_str(), 0, true, "offline");
  if (!ok) {
    Serial.print(" failed rc=");
    Serial.println(mqttClient.state());
    return false;
  }
  Serial.println(" connected");
  mqttClient.subscribe(topicCmd.c_str(), 0);
  mqttClient.subscribe(topicLogCmd.c_str(), 0);
  mqttClient.subscribe(topicOta.c_str(), 0);
  mqttClient.subscribe(topicSim.c_str(), 0);
  mqttClient.publish(topicStatus.c_str(), (const uint8_t*)"online", 6, true);
  publishHeartbeat();
  lastHeartbeatPublish = millis();
  eventsDirty = true;
  stateDirty = true;
  lastStatePublish = 0;
  lastDirtyPublish = 0;
  lastLogFlush = 0;
  logStreaming = false;
  return true;
}

void cloudSetup() {
  otaRemoteInit(cloudPublishOtaStatus);
  baseTopic = String(MQTT_TOPIC_PREFIX) + "/" + MQTT_DEVICE_ID;
  topicCmd = baseTopic + "/cmd";
  topicLogCmd = baseTopic + "/logcmd";
  topicState = baseTopic + "/state";
  topicEvents = baseTopic + "/events";
  topicStatus = baseTopic + "/status";
  topicHeartbeat = baseTopic + "/heartbeat";
  topicLog = baseTopic + "/log";
  topicOta = baseTopic + "/ota";
  topicOtaStatus = baseTopic + "/ota_status";
  topicSim = baseTopic + "/sim";

  mqttTlsClient.setBufferSizes(1024, 512);
  mqttTlsClient.setTrustAnchors(&caCertList);
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setBufferSize(MQTT_BUFFER_SIZE);
  mqttClient.setKeepAlive(30);
  mqttClient.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
  lastMqttAttempt = millis() - MQTT_RECONNECT_INTERVAL_MS;
}

void cloudLoop() {
  if (cloudPaused || localOtaActive()) return;
  if (WiFi.status() != WL_CONNECTED) {
    offline_mode = true;
    logStreaming = false;
    if (otaRemoteActive()) otaRemoteHandleDisconnect();
    otaRemoteLoop();
    return;
  }
  offline_mode = false;

  if (!mqttClient.connected()) {
    logStreaming = false;
    if (otaRemoteActive()) otaRemoteHandleDisconnect();
    otaRemoteLoop();
    if (otaRemoteActive()) return;
    if (millis() - lastMqttAttempt >= MQTT_RECONNECT_INTERVAL_MS) {
      lastMqttAttempt = millis();
      if (mqttBrokerReachable()) {
        connectMqtt();
      }
    }
    return;
  }

  mqttClient.loop();
  otaRemoteLoop();
  if (otaRemoteActive()) {
    logStreaming = false;
    return;
  }
  if (!mqttClient.connected()) return;

  unsigned long now = millis();
  if (now - lastStatePublish >= MQTT_STATE_INTERVAL_MS ||
      (stateDirty && now - lastDirtyPublish >= 500UL)) {
    bool ok = publishState();
    lastDirtyPublish = now;
    if (ok) {
      lastStatePublish = now;
      stateDirty = false;
    }
  }
  if (now - lastHeartbeatPublish >= MQTT_HEARTBEAT_INTERVAL_MS) {
    publishHeartbeat();
  }
  if (eventsDirty) {
    publishEvents();
  }
  if (logStreaming) {
    if (now - lastLogKeepAlive > MQTT_LOG_STREAM_TIMEOUT_MS) {
      logStreaming = false;
      Serial.println("[cloud] Log stream timed out");
    } else if (now - lastLogFlush >= MQTT_LOG_FLUSH_INTERVAL_MS) {
      lastLogFlush = now;
      size_t n = Log.peekLog(logChunk, MQTT_LOG_CHUNK_SIZE);
      if (n > 0) {
        if (mqttClient.publish(topicLog.c_str(), (const uint8_t*)logChunk, (unsigned int)n, false)) {
          Log.consumeLog(n);
        }
      }
    }
  }
}
