#include "logger.h"

RemoteLogger Log;

static char logRing[LOG_RING_SIZE];
static size_t writePos = 0;
static size_t readPos = 0;
static size_t pending = 0;

void RemoteLogger::clearLog() {
  writePos = 0;
  readPos = 0;
  pending = 0;
}

void RemoteLogger::begin(unsigned long baud) {
  clearLog();
  Serial.begin(baud);
}

void RemoteLogger::append(uint8_t c) {
  if (pending < LOG_RING_SIZE) {
    logRing[writePos] = (char)c;
    writePos = (writePos + 1) % LOG_RING_SIZE;
    pending++;
  } else {
    logRing[writePos] = (char)c;
    writePos = (writePos + 1) % LOG_RING_SIZE;
    readPos = (readPos + 1) % LOG_RING_SIZE;
  }
}

size_t RemoteLogger::write(uint8_t c) {
  Serial.write(c);
  append(c);
  return 1;
}

size_t RemoteLogger::write(const uint8_t* buffer, size_t size) {
  if (!buffer || size == 0) return 0;
  Serial.write(buffer, size);
  for (size_t i = 0; i < size; i++) {
    append(buffer[i]);
  }
  return size;
}

size_t RemoteLogger::peekLog(char* out, size_t maxLen) {
  if (!out || maxLen == 0 || pending == 0) return 0;
  size_t n = pending < maxLen ? pending : maxLen;
  size_t pos = readPos;
  for (size_t i = 0; i < n; i++) {
    out[i] = logRing[pos];
    pos = (pos + 1) % LOG_RING_SIZE;
  }
  return n;
}

void RemoteLogger::consumeLog(size_t n) {
  if (n > pending) n = pending;
  readPos = (readPos + n) % LOG_RING_SIZE;
  pending -= n;
}

size_t RemoteLogger::pendingLogBytes() const {
  return pending;
}
