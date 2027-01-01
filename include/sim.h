#ifndef SIM_H
#define SIM_H

#include <Arduino.h>

// Runtime simulation layer. One firmware, toggled from the web dashboard over
// MQTT. Always inactive after boot. While active the real temperature probes,
// burner input and main switch are ignored and all relays are physically held
// off; only the logical output state is tracked.
void simBegin();
void simHandlePacket(const uint8_t* payload, size_t length);

bool simIsActive();
bool simButtonOn();
bool simBurnerOn();
float simReadTemperature(uint8_t channel);

// True once after simulation is disabled so real temps/threshold are refreshed.
bool simTakeThresholdRecalc();

#endif
