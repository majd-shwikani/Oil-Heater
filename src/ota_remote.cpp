#include "main.h"
#include "hardware.h"
#include "sim.h"
#include <Updater.h>
#include <string.h>

static const uint32_t OTA_RTC_MAGIC = 0x4F544131UL;
static const uint32_t OTA_TYPE_START = 0x01;
static const uint32_t OTA_TYPE_DATA = 0x02;
static const uint32_t OTA_TYPE_ABORT = 0x03;

struct OtaRtcMarker {
  uint32_t magic;
  char oldVersion[16];
};

static void (*statusPublisher)(const char*) = nullptr;

static bool otaActive = false;
static bool rebootPending = false;
static unsigned long rebootAt = 0;
static uint32_t otaSize = 0;
static uint32_t otaExpectedCrc = 0;
static uint32_t otaCrc = 0xFFFFFFFFUL;
static uint32_t otaReceived = 0;
static unsigned long lastOtaRx = 0;
static unsigned long lastAckMs = 0;
static uint8_t chunksSinceAck = 0;
static bool ackPending = false;

static uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int j = 0; j < 8; j++) {
      crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
    }
  }
  return crc;
}

static uint32_t readUint32LE(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void otaRtcMarkerClear() {
  OtaRtcMarker m;
  memset(&m, 0, sizeof(m));
  ESP.rtcUserMemoryWrite(0, (uint32_t*)&m, sizeof(m));
}

void otaRtcMarkerWrite() {
  OtaRtcMarker m;
  memset(&m, 0, sizeof(m));
  m.magic = OTA_RTC_MAGIC;
  snprintf(m.oldVersion, sizeof(m.oldVersion), "%.2f", (double)prog_version);
  ESP.rtcUserMemoryWrite(0, (uint32_t*)&m, sizeof(m));
}

static void publishStatusText(const char* status) {
  if (statusPublisher) statusPublisher(status);
}

static void scheduleAck(bool immediate) {
  ackPending = true;
  if (immediate) chunksSinceAck = OTA_ACK_INTERVAL_CHUNKS;
}

static void abortUpdate() {
  if (!Update.isRunning()) return;
  size_t remaining = Update.remaining();
  Update.write((uint8_t*)"", remaining + 1);
  Update.end(false);
}

static void failOta(const char* status, const char* eventMsg) {
  abortUpdate();
  otaActive = false;
  rebootPending = false;
  ackPending = false;
  otaRtcMarkerClear();
  Serial.print("[ota] ");
  Serial.println(status ? status : "failed");
  if (status) publishStatusText(status);
  if (eventMsg && eventMsg[0]) cloudPublishEvent(String(eventMsg));
  cloudMarkStateDirty();
}

static void handleStart(const uint8_t* payload, unsigned int len) {
  if (otaActive || rebootPending) {
    publishStatusText("ERROR busy");
    return;
  }
  if (localOtaActive()) {
    publishStatusText("ERROR busy");
    return;
  }
  if (len != 9) {
    publishStatusText("ERROR bad packet");
    return;
  }
  uint32_t size = readUint32LE(payload + 1);
  uint32_t crc = readUint32LE(payload + 5);
  if (size == 0 || size > OTA_MAX_FIRMWARE_SIZE || size > ESP.getFreeSketchSpace()) {
    publishStatusText("ERROR size invalid");
    return;
  }

  // Flashing ignores every heater state: always force all outputs off and
  // clear the control state before writing anything to flash.
  hwRelaysAllOff();
  global = false;
  stage_1 = false;
  stage_2 = false;
  stage_3 = false;
  cloudMarkStateDirty();

  display.clearDisplay();
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("OTA Update");
  display.setCursor(0, 12);
  display.println("Do not power off");
  display.display();

  otaRtcMarkerWrite();
  otaSize = size;
  otaExpectedCrc = crc;
  otaCrc = 0xFFFFFFFFUL;
  otaReceived = 0;
  chunksSinceAck = 0;
  ackPending = false;
  lastOtaRx = millis();
  lastAckMs = millis();

  if (!Update.begin(otaSize)) {
    otaRtcMarkerClear();
    publishStatusText("ERROR begin failed");
    Serial.println("[ota] Update.begin failed");
    return;
  }

  otaActive = true;
  cloudPublishEvent("OTA Update Started");
  char buf[32];
  snprintf(buf, sizeof(buf), "READY %lu", (unsigned long)otaSize);
  publishStatusText(buf);
}

static void handleData(const uint8_t* payload, unsigned int len) {
  if (!otaActive) {
    publishStatusText("ERROR not ready");
    return;
  }
  if (len < 5 || len > (5 + OTA_CHUNK_SIZE)) {
    failOta("ERROR bad packet", "OTA Update Failed");
    return;
  }
  size_t dataLen = len - 5;
  if (dataLen == 0 || dataLen > OTA_CHUNK_SIZE) {
    failOta("ERROR bad packet", "OTA Update Failed");
    return;
  }
  uint32_t offset = readUint32LE(payload + 1);
  lastOtaRx = millis();

  if (offset > otaSize || dataLen > otaSize - offset) {
    scheduleAck(true);
    return;
  }
  if (offset < otaReceived) {
    scheduleAck(true);
    return;
  }
  if (offset > otaReceived) {
    scheduleAck(true);
    return;
  }

  size_t written = Update.write((uint8_t*)(payload + 5), dataLen);
  if (written != dataLen) {
    failOta("ERROR write failed", "OTA Update Failed");
    return;
  }
  otaCrc = crc32Update(otaCrc, payload + 5, dataLen);
  otaReceived += dataLen;
  chunksSinceAck++;
  scheduleAck(false);

  if (otaReceived == otaSize) {
    uint32_t computed = otaCrc ^ 0xFFFFFFFFUL;
    if (computed != otaExpectedCrc) {
      failOta("ERROR crc mismatch", "OTA Update Failed: CRC");
      return;
    }
    if (!Update.end()) {
      failOta("ERROR end failed", "OTA Update Failed");
      return;
    }
    ackPending = false;
    otaActive = false;
    rebootPending = true;
    rebootAt = millis() + 500UL;
    char buf[32];
    snprintf(buf, sizeof(buf), "DONE %lu", (unsigned long)otaSize);
    publishStatusText(buf);
    cloudPublishEvent("OTA Update Applied, Restarting");
    Serial.println("[ota] upload complete, restarting");
  }
}

void otaRemoteInit(void (*publisher)(const char*)) {
  statusPublisher = publisher;
  otaActive = false;
  rebootPending = false;
}

void otaRemoteHandlePacket(const uint8_t* payload, unsigned int len) {
  if (!payload || len == 0) return;
  uint8_t type = payload[0];
  if (type == OTA_TYPE_START) {
    handleStart(payload, len);
  } else if (type == OTA_TYPE_DATA) {
    handleData(payload, len);
  } else if (type == OTA_TYPE_ABORT) {
    if (otaActive) {
      failOta("ABORTED", "OTA Update Failed");
    }
  } else {
    if (otaActive) {
      failOta("ERROR bad packet", "OTA Update Failed");
    }
  }
}

void otaRemoteLoop() {
  if (rebootPending) {
    if (millis() >= rebootAt) {
      ESP.restart();
    }
    return;
  }
  if (!otaActive) return;
  if (millis() - lastOtaRx > OTA_TIMEOUT_MS) {
    failOta("ERROR timeout", "OTA Update Failed");
    return;
  }
  if (ackPending &&
      (chunksSinceAck >= OTA_ACK_INTERVAL_CHUNKS || millis() - lastAckMs >= OTA_ACK_INTERVAL_MS)) {
    char buf[32];
    snprintf(buf, sizeof(buf), "ACK %lu", (unsigned long)otaReceived);
    publishStatusText(buf);
    ackPending = false;
    chunksSinceAck = 0;
    lastAckMs = millis();
  }
}

bool otaRemoteActive() {
  return otaActive || rebootPending;
}

void otaRemoteHandleDisconnect() {
  if (otaActive) {
    failOta("ERROR disconnected", "OTA Update Failed");
  }
}

bool otaRemoteReadBootResult(char* oldVersion, size_t maxLen) {
  OtaRtcMarker m;
  if (!ESP.rtcUserMemoryRead(0, (uint32_t*)&m, sizeof(m))) return false;
  if (m.magic != OTA_RTC_MAGIC) return false;
  if (oldVersion && maxLen > 0) {
    m.oldVersion[sizeof(m.oldVersion) - 1] = '\0';
    strncpy(oldVersion, m.oldVersion, maxLen - 1);
    oldVersion[maxLen - 1] = '\0';
  }
  otaRtcMarkerClear();
  return true;
}
