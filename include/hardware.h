#ifndef HARDWARE_H
#define HARDWARE_H

#include <Arduino.h>

// Hardware access wrappers used by the control logic. When simulation is
// active, temperature, burner, button and relay access is redirected to the
// simulator; physical relays are kept LOW. Otherwise these behave exactly like
// the direct pin/sensor access they replace.
float hwReadTemperature(uint8_t channel);   // 0 = sun, 1 = com, 2 = in
bool hwBurnerOn();                          // true when the burner flame is on
bool hwButtonOn();                          // true when main_switch is HIGH
void hwRelayWrite(uint8_t pin, uint8_t value);
int hwRelayRead(uint8_t pin);
void hwRelaysAllOff();

#endif
