#ifndef LOGGER_H
#define LOGGER_H

#include <Arduino.h>
#include "config.h"

class RemoteLogger : public Print {
public:
  void begin(unsigned long baud);
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buffer, size_t size) override;
  size_t peekLog(char* out, size_t maxLen);
  void consumeLog(size_t n);
  size_t pendingLogBytes() const;
  void clearLog();

private:
  void append(uint8_t c);
};

extern RemoteLogger Log;

#endif
