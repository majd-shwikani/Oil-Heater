#include "main.h"

void selectChannel(int chnl) {
  int A = bitRead(chnl, 0);
  int B = bitRead(chnl, 1);
  digitalWrite(muxA, A);
  digitalWrite(muxB, B);
}
void temp_get() {
  selectChannel(0);
  delay(100);
  t_sun = ntc0.temperature();
  selectChannel(1);
  delay(100);
  t_com = ntc1.temperature();
  selectChannel(2);
  delay(100);
  t_in = ntc2.temperature();
  Log.print("Temperatures -> Sun: "); Log.print(t_sun);
  Log.print(" | Com: "); Log.print(t_com);
  Log.print(" | In: "); Log.println(t_in);
}
void stage_1_func() {
  Log.println("Stage 1: Starting Pump");
  digitalWrite(pump_relay, HIGH);
  if (0 < t_sun < 35)
    if (t_sun - t_in <= 5 || t_in > t_sun  )
      if (t_in > t_threshold) {
        Log.println("Stage 1 -> Stage 2: Enabling Heater");
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
  if (35 <= t_sun <= 60)
    if (t_sun - t_in <= 12 || t_in > t_sun )
      if (t_in > t_threshold) {
        Log.println("Stage 1 -> Stage 2: Enabling Heater");
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
  if (61 <= t_sun <= 80)
    if (t_sun - t_in <= 17 || t_in > t_sun)
      if ( t_in > t_threshold) {
        Log.println("Stage 1 -> Stage 2: Enabling Heater");
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
}
void stage_2_func() {
  if (0 < t_sun < 35)
    if (t_sun - t_com <= 5 && t_sun > t_threshold) {
      Log.println("Stage 2: Conditions met (Low Temp). Switching Valve.");
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      cloudPublishEvent("Turned To Heater Only");
    }
  if (35 < t_sun < 45)
    if (t_sun - t_com <= 8  && t_sun > t_threshold) {
      Log.println("Stage 2: Conditions met (Mid Temp). Switching Valve.");
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      cloudPublishEvent("Turned To Heater Only");
    }
  if (45 < t_sun < 100  && t_sun > t_threshold)
    if (t_sun - t_com <= 10) {
      Log.println("Stage 2: Conditions met (High Temp). Switching Valve.");
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      cloudPublishEvent("Turned To Heater Only");
    }
  if (t_com > t_sun ) {
    Log.println("Stage 2: Com > Sun. Switching Valve.");
    digitalWrite(valve_relay, HIGH);
    stage_2 = false;
    cloudPublishEvent("Turned To Heater Only");
  }
}
void stage_3_func() {
  if (digitalRead(heater_state) == HIGH) {
    Log.println("Stage 3: Shutting down Heater");
    digitalWrite(heater_relay, LOW);
    digitalWrite(valve_relay, HIGH);
  }
  if (t_in < 48 || t_in <= t_com ) {
    Log.println("Stage 3: Cooling complete. System Ready.");
    digitalWrite(pump_relay, LOW);
    display.clearDisplay();
    display.setTextSize(3);
    display.setCursor(20, 0);
    display.println("Ready");
    display.display();
    global = false;
    stage_3 = false;
    digitalWrite(valve_relay, LOW);
    cloudPublishEvent("Done");
    get_total_burned();
  }
}
void validate_internet() {
  offline_mode = (WiFi.status() != WL_CONNECTED);
}
void interface() {
  display.clearDisplay();
  if (digitalRead(valve_relay) == HIGH)
    display.drawBitmap(0, 0, heater, 32, 32, SSD1306_WHITE);
  else
    display.drawBitmap(0, 0, sun, 32, 32, SSD1306_WHITE);
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(40, 0);
  display.println(int(t_com));
  display.setCursor(40, 16);
  display.println("C");
  display.setCursor(70, 0);
  display.println(int(t_sun));
  display.setCursor(70, 16);
  display.println("S");
  display.setCursor(100, 0);
  display.println(int(t_in));
  display.setCursor(100, 16);
  display.println("I");
  display.display();
}
void calc_oil() {
  bool stateChanged = false;
  if (digitalRead(heater_state) == LOW && oil_check) {
    Log.println("Oil Burner: ON");
    String msg_e;
    msg_e =  F("*");
    msg_e += getdate();
    msg_e += F(" Oil Burner Turned on at ");
    msg_e += gettime();
    cloudPublishEvent(msg_e);
    oil_check = false;
    cap_1 = millis();
    stateChanged = true;
  }
  if (digitalRead(heater_state) == HIGH && !oil_check) {
    Log.println("Oil Burner: OFF");
    String msg_e;
    msg_e = F("*");
    msg_e += getdate();
    msg_e += F(" Oil Burner Turned Off at ");
    msg_e += gettime();
    cloudPublishEvent(msg_e);
    oil_check = true;
    cap_2 = millis();
    burned_sec += (cap_2 - cap_1) / 1000;
    total_burned = burned_sec / 3600.0 * 3.785;
    Log.print("Oil Burned this session: "); Log.println(total_burned);
    stateChanged = true;
  }
  if (stateChanged) {
    cloudMarkStateDirty();
  }
}
void get_total_burned() {
  Log.print("Reporting Total Oil Burned: "); Log.println(total_burned);
  String msg_e;
  msg_e = F("*");
  msg_e += getdate();
  msg_e += F(" Total Burned Oil ");
  msg_e += total_burned;
  msg_e += F(" L");
  cloudPublishEvent(msg_e);
  total_burned = 0.0;
  cloudMarkStateDirty();
}
String getdate()
{
  String currentDate;
  currentDate.reserve(1024);               // prevent ram fragmentation
  unsigned long epochTime = timeClient.getEpochTime();
  struct tm *ptm = gmtime ((time_t *)&epochTime);
  currentDate = String(ptm->tm_year + 1900) + "/" + String(ptm->tm_mon + 1) + "/" + String(ptm->tm_mday);
  return currentDate;
}
String gettime()
{
  String currentTime;
  int time_h;
  String am_pm ;
  currentTime.reserve(1024);               // prevent ram fragmentation
  unsigned long epochTime = timeClient.getEpochTime();
  struct tm *ptm = gmtime ((time_t *)&epochTime);
  time_h = timeClient.getHours();
  if (time_h > 12) {
    time_h = time_h - 12;
    am_pm = F("PM");
  }
  else
    am_pm = F("AM");

  currentTime = time_h ;
  currentTime += F(":");
  currentTime += timeClient.getMinutes() ;
  currentTime += am_pm;
  return currentTime;
}
void get_threshold () {
  Log.println("Calculating Temperature Threshold...");
  selectChannel(0);
  delay(100);
  t_threshold = ntc0.temperature();
  selectChannel(1);
  delay(100);
  t_threshold += ntc1.temperature();
  selectChannel(2);
  delay(100);
  t_threshold += ntc2.temperature();
  t_threshold = t_threshold / 3.0 + 4.0;
  Log.print("New Threshold: "); Log.println(t_threshold);
  String msg;
  msg = "*Threshold Temp Is ";
  msg += t_threshold;
  msg += " C";
  cloudPublishEvent(msg);
}
void handle_button() {
  if (otaRemoteActive()) return;
  if (digitalRead(main_switch) == HIGH && !ignore_but && pressed) {
    Log.println("Button Pressed: System ON");
    global = true;
    stage_1 = true;
    stage_2 = false;
    stage_3 = false;
    pressed = false;
    unpressed = true;
    cloudPublishEvent("Turned On By Button");
    cloudMarkStateDirty();
  }
  if (digitalRead(main_switch) == LOW && !ignore_but && unpressed) {
    Log.println("Button Released: System OFF");
    stage_1 = false;
    stage_2 = false;
    stage_3 = true;
    cloudPublishEvent("Received System Off");
    if (t_in < t_threshold) {
      Log.println("Temp below threshold, skipping Stage 3 pump run");
      digitalWrite(pump_relay, LOW);
      stage_3 = false;
    }
    unpressed = false;
    pressed = true;
    cloudMarkStateDirty();
  }
}
