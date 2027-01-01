#include "main.h"
#include "hardware.h"
#include "sim.h"

static uint8_t relayLogical[17] = {0};

float hwReadTemperature(uint8_t channel) {
  if (simIsActive()) {
    return simReadTemperature(channel);
  }
  selectChannel(channel);
  delay(100);
  if (channel == 0) return ntc0.temperature();
  if (channel == 1) return ntc1.temperature();
  return ntc2.temperature();
}

bool hwBurnerOn() {
  if (simIsActive()) {
    return simBurnerOn();
  }
  return digitalRead(heater_state) == LOW;
}

bool hwButtonOn() {
  if (simIsActive()) {
    return simButtonOn();
  }
  return digitalRead(main_switch) == HIGH;
}

void hwRelayWrite(uint8_t pin, uint8_t value) {
  uint8_t level = value ? HIGH : LOW;
  if (pin < 17) {
    relayLogical[pin] = level;
  }
  if (simIsActive()) {
    // Physical outputs stay locked off while simulating.
    digitalWrite(pin, LOW);
  } else {
    digitalWrite(pin, level);
  }
}

int hwRelayRead(uint8_t pin) {
  if (simIsActive()) {
    return pin < 17 ? relayLogical[pin] : LOW;
  }
  return digitalRead(pin);
}

void hwRelaysAllOff() {
  const uint8_t pins[] = {valve_relay, heater_relay, pump_relay};
  for (uint8_t i = 0; i < sizeof(pins); i++) {
    uint8_t pin = pins[i];
    if (pin < 17) {
      relayLogical[pin] = LOW;
    }
    digitalWrite(pin, LOW);
  }
}
