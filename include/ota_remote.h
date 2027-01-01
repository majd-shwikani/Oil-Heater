#ifndef OTA_REMOTE_H
#define OTA_REMOTE_H

#include <Arduino.h>

void otaRemoteInit(void (*statusPublisher)(const char*));
void otaRemoteHandlePacket(const uint8_t* payload, unsigned int len);
void otaRemoteLoop();
bool otaRemoteActive();
void otaRemoteHandleDisconnect();
bool otaRemoteReadBootResult(char* oldVersion, size_t maxLen);

#endif
