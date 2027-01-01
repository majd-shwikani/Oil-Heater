#include "main.h"
#include "sim.h"
#include "hardware.h"
#include <ArduinoJson.h>

namespace {

const float SIM_MIN_TEMP = -30.0f;
const float SIM_MAX_TEMP = 120.0f;
const float SIM_DEFAULT_T_SUN = 30.0f;
const float SIM_DEFAULT_T_COM = 28.0f;
const float SIM_DEFAULT_T_IN = 30.0f;

struct SimState {
  bool active = false;
  bool burner = false;   // simulated flame
  bool button = false;   // simulated main_switch level
  float tSun = SIM_DEFAULT_T_SUN;
  float tCom = SIM_DEFAULT_T_COM;
  float tIn = SIM_DEFAULT_T_IN;
};

SimState sim;
bool thresholdRecalcPending = false;

float clampValue(float v, float lo, float hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

void syncGlobals() {
  t_sun = sim.tSun;
  t_com = sim.tCom;
  t_in = sim.tIn;
}

void drawSimScreen(bool enabled) {
  display.clearDisplay();
  if (enabled) {
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.println("SIMULATION ON");
    display.println("Outputs OFF");
    display.println("Web dashboard");
  } else {
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(3);
    display.setCursor(20, 0);
    display.println("Ready");
  }
  display.display();
}

void resetControlState() {
  global = false;
  stage_1 = false;
  stage_2 = false;
  stage_3 = false;
  bedroom = 0;
  ignore_but = false;
  pressed = true;
  unpressed = true;
  oil_check = true;
  burned_sec = 0;
  total_burned = 0.0f;
  hwRelaysAllOff();
  cloudMarkStateDirty();
}

void resetSimValues(bool updateThreshold) {
  sim.tSun = SIM_DEFAULT_T_SUN;
  sim.tCom = SIM_DEFAULT_T_COM;
  sim.tIn = SIM_DEFAULT_T_IN;
  sim.burner = false;
  sim.button = false;
  if (updateThreshold) {
    t_threshold = (sim.tSun + sim.tCom + sim.tIn) / 3.0f + 4.0f;
  }
}

void applyEnable(bool enable) {
  if (sim.active == enable) return;

  resetControlState();
  sim.active = enable;

  if (enable) {
    float s = t_sun;
    float c = t_com;
    float i = t_in;
    if (!(s > -20.0f && s < 110.0f)) s = SIM_DEFAULT_T_SUN;
    if (!(c > -20.0f && c < 110.0f)) c = SIM_DEFAULT_T_COM;
    if (!(i > -20.0f && i < 110.0f)) i = SIM_DEFAULT_T_IN;
    sim.tSun = s;
    sim.tCom = c;
    sim.tIn = i;
    sim.burner = false;
    sim.button = false;
    Debug = false;
    // Start with the simulated button released; only an explicit press event
    // should trigger anything after enabling.
    pressed = true;
    unpressed = false;
    t_threshold = (sim.tSun + sim.tCom + sim.tIn) / 3.0f + 4.0f;
    syncGlobals();
    drawSimScreen(true);
    Log.println("Simulation Enabled");
    cloudPublishEvent("Simulation Enabled");
  } else {
    Debug = false;
    pressed = true;
    unpressed = true;
    sim.burner = false;
    thresholdRecalcPending = true;
    drawSimScreen(false);
    Log.println("Simulation Disabled");
    cloudPublishEvent("Simulation Disabled");
  }
  cloudMarkStateDirty();
}

}  // namespace

void simBegin() {
  resetSimValues(true);
  thresholdRecalcPending = false;
}

void simHandlePacket(const uint8_t* payload, size_t length) {
  if (!payload || length == 0 || length > 512) return;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, length);
  if (err) {
    Log.println("Sim: invalid JSON");
    return;
  }

  if (!doc["enable"].isNull()) {
    applyEnable(doc["enable"].as<bool>());
  }

  if (!sim.active) return;

  if (!doc["t_sun"].isNull()) {
    sim.tSun = clampValue(doc["t_sun"].as<float>(), SIM_MIN_TEMP, SIM_MAX_TEMP);
  }
  if (!doc["t_com"].isNull()) {
    sim.tCom = clampValue(doc["t_com"].as<float>(), SIM_MIN_TEMP, SIM_MAX_TEMP);
  }
  if (!doc["t_in"].isNull()) {
    sim.tIn = clampValue(doc["t_in"].as<float>(), SIM_MIN_TEMP, SIM_MAX_TEMP);
  }
  if (!doc["threshold"].isNull()) {
    t_threshold = clampValue(doc["threshold"].as<float>(), -20.0f, 100.0f);
  }
  if (!doc["burner"].isNull()) {
    sim.burner = doc["burner"].as<int>() != 0;
  }
  if (!doc["button"].isNull()) {
    sim.button = doc["button"].as<int>() != 0;
  }

  syncGlobals();
  cloudMarkStateDirty();
}

bool simIsActive() {
  return sim.active;
}

bool simButtonOn() {
  return sim.button;
}

bool simBurnerOn() {
  return sim.burner;
}

float simReadTemperature(uint8_t channel) {
  if (channel == 0) return sim.tSun;
  if (channel == 1) return sim.tCom;
  return sim.tIn;
}

bool simTakeThresholdRecalc() {
  if (!thresholdRecalcPending) return false;
  thresholdRecalcPending = false;
  return true;
}
