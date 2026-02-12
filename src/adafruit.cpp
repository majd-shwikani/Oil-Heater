#include "main.h"

void handlemaster(AdafruitIO_Data *data) {
  Serial.print("Adafruit Master Command: ");
  Serial.println(data->toString());

  if (data->toString() == "ON") {
    global = true;
    stage_1 = true;
    stage_3 = false;
    ignore_but = true;
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    ifft->save("Turned On By Cloud");
    Serial.println("Recived System on");
  }
  if (data->toString() == "OFF") {
    stage_1 = false;
    stage_2 = false;
    stage_3 = true;
    ignore_but = true;
    Serial.println("Received System Off");
    ifft->save("Received System Off");
  }
  if (data->toString() == "FSHUT") {
    global = false;
    stage_1 = false;
    stage_2 = false;
    stage_3 = false;
    ignore_but = true;
    digitalWrite(valve_relay, LOW);
    digitalWrite(heater_relay, LOW);
    digitalWrite(pump_relay, LOW);
    display.clearDisplay();
    display.setTextSize(2);
    display.setCursor(0, 0);
    display.println("Force ShutDown");
    display.display();
  }
  if (data->toString() == "SOL ON") {
    digitalWrite(pump_relay, HIGH);
    global = true;
    stage_2 = false;
    ignore_but = true;
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    ifft->save("Pump On");
  }
  if (data->toString() == "SOL OFF") {
    digitalWrite(pump_relay, LOW);
    global = false;
    ignore_but = true;
    display.clearDisplay();
    display.setTextSize(3);
    display.setCursor(20, 0);
    display.println("Ready");
    display.display();
    ifft->save("Pump Off");
  }
  if (data->toString() == "SHOW TEMP")
    global = true;
  if (data->toInt() == 3) {
    bedroom = 1;
    stage_3 = true;
  }
  if (data->toString() == "Display On")
    display.ssd1306_command(SSD1306_DISPLAYON);
  if (data->toString() == "Display Off")
    display.ssd1306_command(SSD1306_DISPLAYOFF);
  if (data->toString() == "Debug On")
    Debug = true;
  if (data->toString() == "Debug Off")
    Debug = false;
  if (data->toString() == "UP") {
    digitalWrite(valve_relay, LOW);
  }
  if (data->toString() == "DOWN") {
    digitalWrite(valve_relay, HIGH);
  }
  if (data->toString() == "reboot") {
    ESP.restart();
  }
}
void handlet_com(AdafruitIO_Data * data) {
  t_com = data->toInt();
  Serial.print("Adafruit Feed [t_com] Update: "); Serial.println(t_com);
}
void handlet_sun(AdafruitIO_Data * data) {
  t_sun = data->toInt();
  Serial.print("Adafruit Feed [t_sun] Update: "); Serial.println(t_sun);
}
void handlet_in(AdafruitIO_Data * data) {
  t_in = data->toInt();
  Serial.print("Adafruit Feed [t_in] Update: "); Serial.println(t_in);
}
void handlet_thre(AdafruitIO_Data * data) {
  t_threshold = data->toInt();
  Serial.print("Adafruit Feed [threshold] Update: "); Serial.println(t_threshold);
}
void handlefuel(AdafruitIO_Data * data) {
  total_burned = data->toInt();
  Serial.print("Adafruit Feed [fuel] Update: "); Serial.println(total_burned);
}
