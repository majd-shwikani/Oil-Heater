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
}
void stage_1_func() {
  digitalWrite(pump_relay, HIGH);
  if (0 < t_sun < 35)
    if (t_sun - t_in <= 5 || t_in > t_sun  )
      if (t_in > t_threshold) {
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
  if (35 <= t_sun <= 60)
    if (t_sun - t_in <= 12 || t_in > t_sun )
      if (t_in > t_threshold) {
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
  if (61 <= t_sun <= 80)
    if (t_sun - t_in <= 17 || t_in > t_sun)
      if ( t_in > t_threshold) {
        digitalWrite(heater_relay, HIGH);
        stage_2 = true;
        stage_1 = false;
      }
}
void stage_2_func() {
  if (0 < t_sun < 35)
    if (t_sun - t_com <= 5 && t_sun > t_threshold) {
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      ifft->save("Turned To Heater Only");
    }
  if (35 < t_sun < 45)
    if (t_sun - t_com <= 8  && t_sun > t_threshold) {
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      ifft->save("Turned To Heater Only");
    }
  if (45 < t_sun < 100  && t_sun > t_threshold)
    if (t_sun - t_com <= 10) {
      digitalWrite(valve_relay, HIGH);
      stage_2 = false;
      ifft->save("Turned To Heater Only");
    }
  if (t_com > t_sun ) {
    digitalWrite(valve_relay, HIGH);
    stage_2 = false;
    ifft->save("Turned To Heater Only");
  }
}
void stage_3_func() {
  if (digitalRead(heater_state) == HIGH) {
    digitalWrite(heater_relay, LOW);
    digitalWrite(valve_relay, HIGH);
  }
  if (t_in < 48 || t_in <= t_com ) {
    digitalWrite(pump_relay, LOW);
    display.clearDisplay();
    display.setTextSize(3);
    display.setCursor(20, 0);
    display.println("Ready");
    display.display();
    global = false;
    stage_3 = false;
    digitalWrite(valve_relay, LOW);
    ifft->save("Done");
    get_total_burned();
  }
}
void validate_internet() {
  WiFiClient client;
  const char* host = "www.google.com";
  const uint16_t port = 80;
  if (!client.connect(host, port))
    offline_mode = true;
  else
    offline_mode = false;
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
  if (digitalRead(heater_state) == LOW && oil_check) {
    String msg_e;
    msg_e =  F("*");
    msg_e += getdate();
    msg_e += F(" Oil Burner Turned on at ");
    msg_e += gettime();
    ifft->save(msg_e);
    oil_check = false;
    cap_1 = millis();
  }
  if (digitalRead(heater_state) == HIGH && !oil_check) {
    String msg_e;
    msg_e = F("*");
    msg_e += getdate();
    msg_e += F(" Oil Burner Turned Off at ");
    msg_e += gettime();
    ifft->save(msg_e);
    oil_check = true;
    cap_2 = millis();
    burned_sec += (cap_2 - cap_1) / 1000;
    total_burned = burned_sec / 3600.0 * 3.785;
    fuel->save(total_burned);
  }
}
void get_total_burned() {
  String msg_e;
  msg_e = F("*");
  msg_e += getdate();
  msg_e += F(" Total Burned Oil ");
  msg_e += total_burned;
  msg_e += F(" L");
  ifft->save(msg_e);
  total_burned = 0.0;
  fuel->save(total_burned);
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
  String msg;
  msg = "*Threshold Temp Is ";
  msg += t_threshold;
  msg += " C";
  espupdate->save(msg);
}
void handle_button() {
  if (digitalRead(main_switch) == HIGH && !ignore_but && pressed) {
    global = true;
    stage_1 = true;
    stage_2 = false;
    stage_3 = false;
    pressed = false;
    unpressed = true;
    ifft->save("Turned On By Button");
  }
  if (digitalRead(main_switch) == LOW && !ignore_but && unpressed) {
    //if (stage_1 || stage_2) {
    stage_1 = false;
    stage_2 = false;
    stage_3 = true;
    ifft->save("Received System Off");
    if (t_in < t_threshold) {
      digitalWrite(pump_relay, LOW);
      stage_3 = false;
    }
    unpressed = false;
    pressed = true;
  }
}
