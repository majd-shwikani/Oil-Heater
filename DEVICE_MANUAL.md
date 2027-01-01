# Oil Heater Device Manual

## 1. Overview
The controller runs the pump, oil-burner heater and solenoid valve from three temperature sensors. Operate it locally with the physical button and OLED display, or remotely through the browser dashboard over MQTT/TLS. The dashboard has three tabs: **Control**, **Settings**, and **Admin**; simulation is in the Admin tab. Wi-Fi credentials are stored on the device; MQTT broker settings are compiled into the firmware.

## 2. Safety First
- Follow local electrical, plumbing and fuel-burning safety rules.
- Use a stable power supply; never remove power during a firmware update.
- Remote and local flashes are always accepted, whatever the heater state. Starting a flash immediately switches all outputs off (same as **FSHUT**) and pauses control until the device reboots; use **FSHUT** for an immediate remote stop.
- Wi-Fi or MQTT loss does not stop local operation; the device reconnects automatically.
- The dashboard is a convenience control, not a replacement for safety devices.

## 3. Hardware and Display
The ESP8266 controller has an OLED display, three thermistors, relay outputs and a `main_switch` button.

- Boot: `Ver <version>`, `WiFi OK` or `Offline`, then `Ready`.
- Running: temperatures `C` = `t_com`, `S` = `t_sun`, `I` = `t_in`. Sun icon = valve LOW; heater icon = valve HIGH.
- `Force ShutDown` appears after FSHUT; `WiFi Setup` in provisioning mode; `OTA Update / Do not power off` during updates.
- `main_switch` ON (HIGH) starts the system (Stage 1). OFF (LOW) stops it; cooldown may run.
- After remote `ON`, `OFF`, `FSHUT`, `SOL ON` or `SOL OFF`, the local button is ignored until restart.

## 4. First-Time Wi-Fi Setup
1. Power on. With no saved Wi-Fi, the OLED shows `WiFi Setup`, `Oil Heater`, `192.168.4.1`, `oil-heater.local`; outputs stay OFF.
2. Join the open Wi-Fi access point **Oil Heater** from a phone or computer.
3. Open `http://192.168.4.1` (or `http://oil-heater.local`). Use **Scan** or type the 2.4 GHz network name.
4. Enter the password and select **Save & Restart**. The device reboots and joins the network.
5. Wait for `WiFi OK` then `Ready`. On the local network, use `oil-heater.local`.

To change Wi-Fi: while running, toggle `main_switch` ON/OFF 5 complete times within 10 seconds. Outputs turn OFF, saved Wi-Fi is erased, and the device restarts in AP mode.

## 5. Connecting the Dashboard
1. Open the dashboard from its HTTPS address, or serve the `web/` folder over local HTTPS. Use the **Control**, **Settings**, and **Admin** tabs to switch pages.
2. Open **Settings** and enter broker URL `wss://<broker-host>:8084/mqtt` (plain `ws://` is rejected), base topic `oilheater/heater1` (default), and the web MQTT username/password.
3. Select **Connect**. The broker URL, topic, username, and password are saved in this browser and reconnect automatically next time the page is opened.
4. Connect once here; switching between Control and Admin keeps the connection without asking for the password again. Use **Disconnect** to end the session or **Forget saved info** to clear all saved connection info (including the password).
5. Wait for **Connected** and **Device online** with a fresh heartbeat. The Control tab shows host, IP, firmware, uptime, signal, temperatures, threshold, oil total, stages and relay states.

## 6. Daily Operation

### Local use
When running, the controller evaluates temperatures every 2 seconds and runs Stage 1/2/3 automatically. Set `main_switch` ON to start; OFF to stop. Local control continues when the network is down.

### Remote commands
Send commands to `<base>/cmd`; they are accepted only when the device is online and not updating. `FSHUT` and `reboot` require confirmation.

| Command | Action |
|---|---|
| `ON` | Start system (Stage 1); display off |
| `OFF` | Stop system; start cooldown |
| `FSHUT` | Immediate shutdown: pump, heater, valve OFF |
| `SOL ON` / `SOL OFF` | Pump/solenoid ON / OFF |
| `UP` / `DOWN` | Valve UP / DOWN |
| `SHOW TEMP` | Set running/display mode active |
| `3` | Bedroom / Stage 3 mode |
| `Display On` / `Display Off` | OLED on / off |
| `Debug On` / `Debug Off` | Debug behavior on / off |
| `reboot` | Restart controller |

## 7. Remote Logs
Open the **Admin** tab and select **Start Log Stream** to receive the recent log buffer and live application output. The dashboard buffers split lines, adds browser timestamps and keeps up to 2000 lines or 100 KB. **Stop** sends OFF; the device also stops after 30 seconds without keepalive. Streaming stops if the device goes offline, OTA begins, or you leave the Admin tab. **Pause**, **Clear**, **Copy** and **Download** are available.

## 8. Firmware Update

Two independent update paths are always available: remote (MQTT OTA, works from anywhere) and local (LAN OTA, works on the same WiFi with or without internet). They do not depend on each other and both accept the update in any heater state; only one update can run at a time.

### Remote update (MQTT OTA)
1. Device online with a fresh heartbeat (see Section 5).
2. Open the **Admin** tab. In **Firmware Update**, select the compiled `.bin` file (maximum 1 MiB) and select **Flash Firmware**; confirm. Leaving Admin during an upload asks before aborting it.
3. Keeping the tab open and power stable, flashing starts by switching all outputs off and showing `OTA Update`; the device receives chunks over MQTT/TLS, verifies CRC32 and acknowledges progress.
4. On success it sends `DONE`, reboots, and the dashboard waits for reconnection; the new version appears in state and events.
5. On failure it sends `ERROR` or aborts; the old firmware keeps running. Use **Cancel** to send ABORT. Retry with a stable connection and correct file.

### Local update (LAN OTA)
1. The heater and your computer must be on the same WiFi network; the internet/MQTT status does not matter.
2. Find the device on the network: use `oil-heater.local` or its IP address (shown in the dashboard state, the router's device list, or the 115200-baud serial boot log).
3. From the project folder run:
   `pio run -e d1_mini_ota -t upload`
   If `oil-heater.local` does not resolve on your computer, pass the IP:
   `pio run -e d1_mini_ota -t upload --upload-port 192.168.1.50`
4. Flashing starts by switching all outputs off and showing `OTA Update / Do not power off`. Progress is shown on the OLED and the upload ends with an automatic reboot.
5. Keep power stable during the upload. If it fails, the old firmware keeps running and the OLED returns to its normal screen; simply retry.
6. Local OTA is always listening whenever WiFi is connected (it does not need a reboot or an internet connection). By default it has no password; to require one, set `LOCAL_OTA_PASSWORD` in `include/secrets.h` (same value in `upload_flags = --auth=...` in `platformio.ini`).

Recovery: use 115200-baud USB serial logs, local LAN OTA, or USB reflash.

## 9. Reset and Troubleshooting
- `WiFi Setup` on the OLED: no saved Wi-Fi; repeat Section 4.
- Dashboard waiting/offline: check power, 2.4 GHz Wi-Fi, broker URL, web credentials, device status/heartbeat, CA certificate and ACLs.
- Commands disabled: connect in **Settings** and wait for a fresh heartbeat; controls are blocked while offline, stale or during OTA.
- Wi-Fi reset: 5 toggles within 10 seconds; this erases Wi-Fi only, not firmware or broker settings.
- Offline: local control continues; MQTT reconnects automatically.

## 10. Administrator Setup
1. Copy `include/secrets.example.h` to `include/secrets.h`; set broker host, CA certificate and device MQTT credentials.
2. Build and flash over USB: `pio run -e d1_mini -t upload`; later local updates over WiFi: `pio run -e d1_mini_ota -t upload` (see Section 8).
3. Configure broker authentication and ACLs for the device and dashboard accounts.
4. Host only static `web/` assets over HTTPS; never publish firmware binaries or `include/secrets.h`.
5. Topics under `<base>`: `cmd`, `logcmd`, `state`, `events`, `status`, `heartbeat`, `log`, `ota`, `ota_status`, `sim`.

## 11. Simulation Mode
The single firmware includes a built-in simulator for testing without real temperatures or a real burner. In the **Admin** tab, find the **Simulation** card and use **Enable Simulation**.

- Simulation is always OFF after a reboot. Enabling or disabling it resets the heating cycle and turns all outputs off.
- While ON, the device ignores the real temperature probes, burner sensor and main switch. Pump, heater and valve are physically held OFF; the OLED shows `SIMULATION ON` and the dashboard shows a Simulation ON banner. Relay states shown in the dashboard are the simulated logical states.
- **Simulated inputs**: set Sun/Com/In temperatures and threshold, toggle the fake burner flame, or press/release the fake main switch.
- While simulation is ON the Start/Stop commands in the Control tab operate on the simulated world.
- `state` includes `sim` and `sim_button`; the `sim` topic accepts JSON controls such as `{"enable":true}`, `{"t_sun":42,"t_com":32,"t_in":38,"threshold":25}`, `{"burner":1}`, `{"button":1}`. No changes are persisted.
