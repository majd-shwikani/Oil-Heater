# Oil-Heater MQTT Cloud Migration — Implementation Design

This document is the implementation contract for migrating the Oil-Heater firmware and tooling away from Adafruit IO to a portable MQTT-over-TLS architecture with a free hosted broker (EMQX Cloud Serverless) and a static web dashboard with remote serial logs.

Read this entire document before editing code.

**Primary rule — control transport only:** The sole goal of this migration is to change **how the device is controlled and observed** (Adafruit IO -> MQTT + web dashboard, hardcoded WiFi -> WiFi provisioning portal, remote logs, remote OTA). The **heater control logic and the device's runtime behavior must remain untouched**. Do not change pin assignments, relay/valve/pump/heater behavior, stage conditions, thresholds, timing, local button behavior, display behavior, oil calculation, or safety behavior. Refactors are limited to replacing the control/telemetry transport and removing dead Adafruit code; any change that could alter how the heater physically behaves is out of scope.

---

## 1. Goals and constraints

### Goals
1. Remove all Adafruit IO usage and the `adafruit/Adafruit IO Arduino` dependency.
2. Control the heater from a web dashboard anywhere over the internet.
3. See live and recent ESP8266 `Serial` output remotely from the dashboard.
4. Flash new firmware to the ESP8266 on demand by sending a `.bin` from the dashboard, using the same authenticated MQTT connection.
5. Preserve existing local behavior (button, stage logic, OTA, display, oil calculation) when the internet or broker is unavailable.
6. Keep the device portable: moving to another MQTT broker must require changing only connection settings, not control logic or dashboard UI.
7. Send a periodic heartbeat from the ESP so the dashboard/user can confirm the device is online and actively connected (beyond the retained `online` status).
8. Give the device a friendly local DNS name (`oil-heater.local`) instead of requiring the user to remember/type its IP address.

### Hard constraints
- **Do not change heater control logic or device behavior.** This migration changes only how the device is controlled/monitored; existing stage logic (`stage_1_func`, `stage_2_func`, `stage_3_func`, `calc_oil`, `get_total_burned`, `get_threshold`), thresholds, pin assignments, relay/valve/pump/heater actions, display/output behavior, local button semantics, and safety timing must stay functionally identical.
- Target board is **ESP8266 `d1_mini`**, 4 MB flash, no PSRAM, limited RAM/heap. Avoid large buffers, heap fragmentation, and heavy JSON libraries in hot paths.
- Free-only setup: **EMQX Cloud Serverless** (free tier) + **static web page** on Cloudflare Pages or GitHub Pages. No VPS, no additional hardware, no Adafruit/Firebase.
- Security:
  - TLS certificate verification is required; do **not** commit `setInsecure()` in final code.
  - MQTT username/password authentication is required (EMQX Serverless has no anonymous access); apply per-user ACLs from §5 and deny-all fallback. Anyone with the `oilheater-web` credentials can control the heater and flash firmware—protect them as admin credentials.
  - No broker credentials or WiFi credentials in git. Use gitignored `include/secrets.h`; never publish `firmware.bin` or old `.bin` files.
  - The web page must never hardcode credentials; the user enters them at runtime. Connection settings (including the web password) are saved in browser `localStorage` for auto-connect, and cleared by "Forget saved info" (never in URL/console).
  - The dashboard is assumed public (e.g. GitHub Pages): keep any public Pages repo limited to sanitized `web/` static assets only, vendor/pin MQTT.js with SRI if CDN, render all MQTT payloads as text (`textContent`, no `innerHTML`), and protect the GitHub/Cloudflare account with 2FA.
  - Broker auth + topic ACLs + TLS are the real access control; do not rely on hiding the public page or broker host.
- Do not commit anything to git unless explicitly asked.

### Non-goals
- Remote firmware update is **on-demand MQTT upload only** (see §4.12):
  - No GitHub/HTTPS/cloud-hosted firmware pull, no public firmware URL, no external download.
  - No automatic/boot-time update checks and no background update polling; the device flashes only when the user explicitly uploads a new `.bin` from the dashboard.
  - No automatic rollback and no dual-bank A/B update; keep existing local ArduinoOTA as a fallback.
- No multi-device provisioning portal.
- No changes to temperature calculations, stage conditions, thresholds, or relay polarities.
- Remote serial logging is **Option 1 only** (on-demand live + recent RAM backlog):
  - No always-on log publishing or retained log history topics.
  - No persistent logs across reboots, no full 24/7 log archive, no crash-stack capture (`EspSaveCrash` is not included), and no USB serial bridge.
  - RAM ring buffer only. Boot logs from the current boot are captured once WiFi/MQTT connects.
- No account system beyond MQTT broker credentials.

### Remote serial logging decision (confirmed: Option 1)

The user selected **on-demand live logs + recent backlog**:
- Hidden by default; the user clicks **Start Log Stream** in the dashboard.
- Device sends the latest RAM ring-buffer contents (backlog, default `LOG_RING_SIZE = 2048` bytes) first, then live serial output.
- Streaming stops on dashboard `OFF`, on browser page close (best effort), or after 30 s without dashboard keepalive.
- Captured: all application output routed through `Log` from the start of setup (boot messages, WiFi connect dots, temperatures, stage transitions, oil burner/fuel, button presses, cloud commands, threshold, OTA status). Startup output before WiFi/MQTT connects stays in the ring buffer and is sent as backlog once streaming starts after connection.
- Not captured: ESP8266 boot-ROM output before Arduino setup, crash/watchdog traces across a reset, logs older than the ring buffer, or history while the dashboard is closed.
- Raw serial bytes are preserved (no device-side timestamp prefix). The dashboard adds local receive timestamps in its own display column; the retained `events` panel uses device date/time.
- Cloud transport diagnostics (each reconnect/publish attempt) stay on USB `Serial` only, not in the remote log stream, to avoid recursive log feedback. Dashboard `status`/`state` show connectivity.

---

## 2. Current state (reference)

Relevant existing files:
- `platformio.ini` — depends on `adafruit/Adafruit IO Arduino`.
- `include/config.h` — Adafruit IO user/key, WiFi SSID/password (hardcoded at lines 23–24), `AdafruitIO_WiFi io`.
- `include/main.h` — pins, globals, Adafruit feed pointers/prototypes.
- `src/main.cpp` — Adafruit feed setup, command/feed handlers, sync every 6 s inside `if (global)`, WiFi connect hardcoded (`"Espressif"`/`"Centrino2121"` at line 67), `io.run()`.
- `src/adafruit.cpp` — `handlemaster()` command mapping; legacy `ifft->save()` events and unused feed handlers (`handlet_com`, `handlet_sun`, `handlet_in`, `handlet_thre`, `handlefuel`) are stripped in this migration.
- `src/functions.cpp` — control logic, legacy `ifft->save()` events, `fuel->save()`, `espupdate->save()`, `validate_internet()`; events/telemetry move to cloud and dead code is removed.
- `src/OTA.cpp` — ArduinoOTA setup; currently calls `WiFi.begin()` again (line 6) and uses `Serial`.
- `serial_reader.py` — local USB serial reader.

Existing command strings from `handlemaster()` must be preserved exactly:

| Command string | Behavior (preserve existing logic) | Event previously sent |
|---|---|---|
| `ON` | `global=true; stage_1=true; stage_3=false; ignore_but=true;` display off | `Turned On By Cloud` |
| `OFF` | `stage_1=false; stage_2=false; stage_3=true; ignore_but=true;` | `Received System Off` |
| `FSHUT` | `global=false; stage_1/2/3=false; ignore_but=true;` valve/heater/pump LOW; display "Force ShutDown" | none |
| `SOL ON` | pump HIGH; `global=true; stage_2=false; ignore_but=true;` display off | `Pump On` |
| `SOL OFF` | pump LOW; `global=false; ignore_but=true;` display "Ready" | `Pump Off` |
| `SHOW TEMP` | `global=true` | none |
| `3` | `bedroom=1; stage_3=true;` | none |
| `Display On` | `display.ssd1306_command(SSD1306_DISPLAYON)` | none |
| `Display Off` | `display.ssd1306_command(SSD1306_DISPLAYOFF)` | none |
| `Debug On` | `Debug=true` | none |
| `Debug Off` | `Debug=false` | none |
| `UP` | `digitalWrite(valve_relay, LOW)` | none |
| `DOWN` | `digitalWrite(valve_relay, HIGH)` | none |
| `reboot` | `ESP.restart()` | none |

Legacy event calls (`ifft->save(...)`) to replace with `cloudPublishEvent(...)`:
- `Turned On By Cloud`, `Received System Off`, `Pump On`, `Pump Off` (adafruit.cpp)
- `Turned To Heater Only` (x4 in `stage_2_func`)
- `Done` (in `stage_3_func`)
- Oil burner ON/OFF messages in `calc_oil` (`"*<date> Oil Burner Turned on/off at <time>"`)
- Total burned message in `get_total_burned` (`"*<date> Total Burned Oil ... L"`)
- Threshold message in `get_threshold` (previously `espupdate->save`)
- `Turned On By Button`, `Received System Off` (in `handle_button`)

Legacy `fuel->save(total_burned)` becomes part of state telemetry; see §4.6.

---

## 3. Cloud architecture

```
ESP8266 (Oil-Heater) --MQTT over TLS, port 8883--> EMQX Cloud Serverless <--WSS, port 8084-- Browser dashboard
```

Base topic: `oilheater/heater1` (derived from `oilheater/` + `MQTT_DEVICE_ID`).

Firmware update uses the same broker/auth/TLS session: browser uploads a selected `.bin` in chunks to `.../ota`, device writes it to flash and reboots; `.../ota_status` carries progress/acks. No firmware hosting is involved.

### Topic contract

| Topic | Direction | Retained | QoS | Payload |
|---|---|---|---|---|
| `oilheater/heater1/cmd` | web -> device | no | 0 | Plain text command string from table above |
| `oilheater/heater1/logcmd` | web -> device | no | 0 | `ON` or `OFF` |
| `oilheater/heater1/state` | device -> web | yes | 0 | JSON telemetry object (§5) |
| `oilheater/heater1/events` | device -> web | yes | 0 | JSON event ring (§6) |
| `oilheater/heater1/status` | device -> web | yes | 0 | `online` / `offline` (LWT `offline`) |
| `oilheater/heater1/heartbeat` | device -> web | no | 0 | JSON liveness payload (uptime/rssi/host), every `MQTT_HEARTBEAT_INTERVAL_MS` |
| `oilheater/heater1/log` | device -> web | no | 0 | Raw text chunk (<= 512 bytes) |
| `oilheater/heater1/ota` | web -> device | no | 0 | Binary OTA protocol (§4.12) |
| `oilheater/heater1/ota_status` | device -> web | no | 0 | ASCII OTA status/acks (§4.12) |

Notes:
- Publish `status=online` retained after each successful connect. Configure MQTT Last Will as `status=offline` retained so the dashboard sees offline if the ESP dies.
- Publish `state` retained every `MQTT_STATE_INTERVAL_MS` (6000 ms) plus immediately after connect/changes.
- Publish `heartbeat` non-retained every `MQTT_HEARTBEAT_INTERVAL_MS` (5000 ms) only while MQTT is connected; heartbeat proves the link/device is alive even between retained `state` updates. Stop/resume with connection; suppress while `otaRemoteActive()` (only OTA traffic allowed during flash). Do not retain it so reconnecting clients cannot see a stale heartbeat as live.
- Publish `events` retained whenever an event is added and on connect if dirty.
- Never retain `cmd`, `logcmd`, `log`, `heartbeat`, `ota`, or `ota_status`.

### EMQX Serverless constraints to respect
- Only TLS ports: `mqtts` 8883 (ESP), `wss` 8084 (browser). Path for MQTT.js: `wss://<host>:8084/mqtt`.
- Free quota: 1,000,000 session minutes/month, 1 GB traffic/month, 1,000,000 rule actions/month. Set deployment spend limit to `0`; no card needed.
- Max 10 publish messages/second per client; max 10 subscriptions per client.
- Max message size 1 MB; retained messages allowed.
- Free deployment with no client connections for 30 days is stopped; the permanently connected ESP prevents this in normal use.
- Download the deployment CA certificate from the EMQX Overview page; use it in firmware.

---

## 4. File-by-file implementation plan

### 4.1 `platformio.ini`
- Remove `adafruit/Adafruit IO Arduino`.
- Keep Adafruit GFX/SSD1306, NTPClient, SmoothThermistor.
- Add `knolleary/PubSubClient@^2.8`.
- Do **not** add ArduinoJson for cloud telemetry; use fixed-size `char` buffers and `snprintf` for JSON to minimize RAM/flash usage. `bblanchon/ArduinoJson` is allowed **only** for the WiFi provisioning config in §4.13 (matching the Lumina project), loaded during setup, never in `loop()` hot paths.
- No new library for remote OTA or WiFi provisioning: ESP8266 core `Update`/`Updater`, `ESP8266WebServer`, `DNSServer`, and `LittleFS` are built in; do not add external HTTP clients or WiFiManager.
- Do **not** add `WiFiManager`; implement the small portal in `src/wifi_portal.cpp` per §4.13 to keep the UI/behavior consistent with Lumina.

### 4.2 Secrets and configuration

Create `include/secrets.example.h` (tracked, placeholders only). WiFi credentials are **not** in this file anymore (see §4.13):
```cpp
#pragma once
#define MQTT_HOST "your-deployment.emqxsl.com"
#define MQTT_PORT 8883
#define MQTT_DEVICE_USER "oilheater-device"
#define MQTT_DEVICE_PASS "change-me-device-password"
#define MQTT_DEVICE_ID "heater1"
#define MQTT_CLIENT_ID "oilheater-heater1-esp8266"

#define MQTT_CA_CERT R"PEM(-----BEGIN CERTIFICATE-----
REPLACE WITH CA CERTIFICATE DOWNLOADED FROM EMQX OVERVIEW PAGE
-----END CERTIFICATE-----
)PEM"
```

- Add `include/secrets.h` to `.gitignore`.
- Create a local `include/secrets.h` from the example so the project compiles; do not commit it. The user fills in real values and the EMQX CA certificate.
- The web username/password are **not** in firmware; they are entered by the user in the dashboard.
- MQTT OTA needs no extra secrets, URLs, or credentials; it reuses the broker connection. Do not add firmware URLs/tokens.

Rewrite `include/config.h`:
- Remove all Adafruit IO text/includes/objects; add `#include "secrets.h"`.
- Remove `WIFI_SSID`/`WIFI_PASS`; WiFi credentials are loaded at runtime from LittleFS `/wifi.json` (see §4.13).
- Add WiFi provisioning constants:
```cpp
#define AP_SSID "Oil Heater"
#define WIFI_CONFIG_PATH "/wifi.json"
#define WIFI_CONNECT_TIMEOUT_MS 35000UL
#define WIFI_RESET_CYCLES 5
#define WIFI_RESET_WINDOW_MS 10000UL
#define WIFI_BUTTON_DEBOUNCE_MS 50UL
#define MDNS_HOSTNAME "oil-heater"
```
- Add MQTT/cloud constants:
```cpp
#define MQTT_TOPIC_PREFIX "oilheater"
#define MQTT_STATE_INTERVAL_MS 6000UL
#define MQTT_HEARTBEAT_INTERVAL_MS 5000UL
#define MQTT_HEARTBEAT_TIMEOUT_MS 15000UL
#define MQTT_RECONNECT_INTERVAL_MS 10000UL
#define MQTT_LOG_CHUNK_SIZE 512
#define MQTT_LOG_FLUSH_INTERVAL_MS 500UL
#define MQTT_LOG_STREAM_TIMEOUT_MS 30000UL
#define MQTT_BUFFER_SIZE 1024
#define LOG_RING_SIZE 2048
#define EVENT_RING_SIZE 5
#define OTA_CHUNK_SIZE 900
#define OTA_ACK_INTERVAL_CHUNKS 2
#define OTA_ACK_INTERVAL_MS 250UL
#define OTA_TIMEOUT_MS 15000UL
#define OTA_MAX_FIRMWARE_SIZE 1048576UL
```
- Keep all pin definitions and `prog_version`.
- Do not raise `MQTT_BUFFER_SIZE` for OTA: a 900-byte data chunk plus protocol/topic fits in 1024 (see §4.12).

### 4.3 `include/main.h`
- Remove Adafruit declarations/pointers (`group`, `master`, `jsonfeed`, `espupdate`, `fuel`, `ifft`) and handler prototypes.
- Include `logger.h` and `ota_remote.h`; declare cloud API:
```cpp
void cloudSetup();
void cloudLoop();
void cloudPublishEvent(const String& msg);
void cloudMarkStateDirty();
bool cloudConnected();
void cloudPublishOtaStatus(const char* status);
```
- Keep existing globals, pin definitions, temperature/control function prototypes, `OTA()`.
- `otaRemoteActive()` (from `ota_remote.h`) is used in `main.cpp`/`functions.cpp` to block local control while flashing.
- Add `extern RemoteLogger Log;` or include it from `logger.h`.
- Keep `validate_internet()` prototype, but it will become a simple WiFi status check (see §4.8).

### 4.4 `include/logger.h` + `src/logger.cpp` (new)
Create a `Print`-compatible teeing logger:
```cpp
class RemoteLogger : public Print {
public:
  void begin(unsigned long baud);
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buffer, size_t size) override;
  size_t peekLog(char* out, size_t maxLen);
  void consumeLog(size_t n);
  size_t pendingLogBytes() const;
  void clearLog();
};
extern RemoteLogger Log;
```
Implementation requirements:
- Static circular byte buffer `char logRing[LOG_RING_SIZE]` (no heap). Track `writePos`, `readPos`, `pending`.
- `write()` sends bytes to hardware `Serial` and appends to ring; if full, drop oldest bytes (advance `readPos`).
- `peekLog()` copies up to `maxLen` pending bytes without consuming; handles wrap-around.
- `consumeLog(n)` advances `readPos` and reduces `pending` after a successful MQTT publish.
- `begin(baud)` initializes ring and calls `Serial.begin(baud)`.
- `Print` methods (`print`, `println`, `printf`) are inherited; verify `printf` works on ESP8266 `Print`; if not, implement a variadic helper or use `snprintf`.
- Do not allocate `String` in `write()`.

### 4.5 `src/cloud.cpp` (new; replaces `src/adafruit.cpp`)
Delete `src/adafruit.cpp`. Implement all MQTT logic in `cloud.cpp`.

Globals:
- `WiFiClientSecure mqttTlsClient;`
- `PubSubClient mqttClient(mqttTlsClient);`
- `String baseTopic;` (built once in `cloudSetup` as `String(MQTT_TOPIC_PREFIX) + "/" + MQTT_DEVICE_ID`)
- Topic strings or helper `topic("cmd")`; prefer fixed `String` built once to avoid per-loop allocations.
- Event ring: `char eventTimes[EVENT_RING_SIZE][24]`, `char eventMsgs[EVENT_RING_SIZE][80]`, count/head, `volatile bool eventsDirty`.
- State dirty flag, last state publish time, last heartbeat publish time, last MQTT connect attempt time, log streaming state/last keepalive/last flush time.
- Heartbeat payload scratch buffer (small fixed `char`, e.g. 96 bytes) using `snprintf`.
- Log payload scratch `char logChunk[MQTT_LOG_CHUNK_SIZE]` (static, not stack).
- State/events JSON scratch buffers sized enough for payload + topic under `MQTT_BUFFER_SIZE` (e.g. 768 bytes).
- OTA state lives in `ota_remote.cpp`; `cloud.cpp` routes `.../ota` payloads and publishes `ota_status` via `cloudPublishOtaStatus()`.

`cloudSetup()`:
- `otaRemoteInit(cloudPublishOtaStatus);`
- `mqttTlsClient.setCACert(MQTT_CA_CERT);` — no `setInsecure()`.
- Optional memory tuning if needed: `mqttTlsClient.setBufferSizes(1024, 512);` — verify against available heap; adjust only if necessary.
- `mqttClient.setServer(MQTT_HOST, MQTT_PORT);`
- `mqttClient.setCallback(mqttCallback);`
- `mqttClient.setBufferSize(MQTT_BUFFER_SIZE);`
- `mqttClient.setKeepAlive(30);`
- Build topics/baseTopic. Do not block waiting for a connection here.

`cloudLoop()` (called every `loop()` iteration):
1. If `WiFi.status() != WL_CONNECTED`: set `offline_mode = true`; do not attempt MQTT connect; return.
2. Set `offline_mode = false`.
3. If not connected: throttled reconnect attempt every `MQTT_RECONNECT_INTERVAL_MS` (non-blocking between attempts). On connect:
   - Connect with client ID, device username/password, will topic `.../status`, will QoS 0, willRetain true, will message `offline`.
   - Subscribe to `.../cmd`, `.../logcmd`, and `.../ota`.
   - Publish `status=online` retained.
   - Publish an immediate `heartbeat` (non-retained) and reset `lastHeartbeatPublish`, so the dashboard gets liveness right away on connect/reconnect.
   - Mark state and events dirty.
4. If connected:
   - `mqttClient.loop();`
   - `otaRemoteLoop();` every iteration (timeout/ACK/restart handling, §4.12).
   - While `otaRemoteActive()`: skip state/events/heartbeat periodic publishes and log-stream flush; only OTA status/ACK traffic is allowed (keeps publish rate under EMQX limit). On OTA abort/failure, resume normal publishing, reset heartbeat timer, and mark state dirty.
   - Otherwise publish retained state when `millis() - lastStatePublish >= MQTT_STATE_INTERVAL_MS` or `stateDirty` (throttle dirty publishes to no faster than ~500 ms).
   - Publish non-retained heartbeat to `.../heartbeat` when `millis() - lastHeartbeatPublish >= MQTT_HEARTBEAT_INTERVAL_MS`; update `lastHeartbeatPublish` on successful publish. Heartbeat is independent of `state`/`global` and keeps running while idle/off.
   - Publish retained events if `eventsDirty`.
   - Flush log stream: see §4.7.
5. Never block the control loop with long retry loops. A failed TLS connect may take a few seconds; keep attempts throttled and let the local control loop run between attempts.

`mqttCallback(char* topic, byte* payload, unsigned int length)`:
- **Branch on topic before text parsing:** if topic equals `.../ota`, call `otaRemoteHandlePacket(payload, length)` directly (binary; do not copy to the 64-byte text buffer). Ignore OTA packets while disconnected (callback only runs connected).
- For other topics, copy payload into a null-terminated `char buf[64]`; ignore longer payloads; trim trailing whitespace/CR/LF.
- If topic equals `.../cmd`: if `!otaRemoteActive()` call `cloudHandleCommand(String(buf))`; otherwise ignore.
- If topic equals `.../logcmd`: ignore while `otaRemoteActive()`; if `ON`, set `logStreaming=true` and refresh `lastLogKeepAlive=millis()`; if `OFF`, set `logStreaming=false`.
- Do not log per-publish/transport events through `Log` here; see feedback-loop warning in §4.7.

`cloudHandleCommand(const String& cmd)`:
- Implement exactly the legacy mapping in §2 (same relay/valve/display/stage/global/bedroom/debug assignments).
- Replace all legacy `ifft->save(...)` with `cloudPublishEvent(...)` with the same message strings.
- Keep serial messages via `Log.print/println` for command receipt (safe; not per-publish).
- `reboot` calls `ESP.restart()`.
- Unknown commands are ignored (optionally log via `Log`); do not alter state.
- Never invoked while OTA is active; OTA must not be interrupted by control commands.

`cloudPublishEvent(const String& msg)`:
- Store `{timestamp, message}` into the 5-entry ring (overwrite oldest). Timestamp uses existing `getdate()` + `gettime()` helpers (or `timeClient.getFormattedTime()` if simpler; keep format readable). Truncate message to buffer size.
- Set `eventsDirty=true`; if connected, publish immediately (or let next `cloudLoop` publish). Publishing from inside command callback is fine with PubSubClient, but setting dirty and publishing in `cloudLoop` is safer; either is acceptable as long as retained events are published on connect.

`cloudMarkStateDirty()`: sets a flag so next `cloudLoop` publishes state promptly.

`cloudConnected()`: returns `mqttClient.connected()`.

`cloudSetup()` and `cloudLoop()` must compile and work even if no `secrets.h` values are valid; runtime TLS failure simply retries.

### 4.6 JSON payloads

Use fixed char buffers and `snprintf`, no heap/dynamic JSON.

#### `state` topic payload (retained, <= ~500 bytes)
```json
{"fw":"12.00","uptime":123,"rssi":-58,"ip":"192.168.1.42","host":"oil-heater.local","t_com":42.50,"t_sun":71.20,"t_in":21.40,"t_threshold":30.00,"total_burned":0.16,"stage_1":false,"stage_2":true,"stage_3":false,"global":true,"bedroom":0,"debug":false,"pump":1,"heater":1,"valve":0,"burner":1}
```
Field definitions:
- `fw`: current `prog_version` formatted to 2 decimals (e.g. `12.00`).
- `uptime`: `millis() / 1000`.
- `rssi`: `WiFi.RSSI()`.
- `ip`: `WiFi.localIP().toString()`.
- `host`: friendly local DNS/mDNS name `"oil-heater.local"` (from `MDNS_HOSTNAME`, see §4.13); dashboard shows it instead of/alongside the raw IP.
- `t_com`, `t_sun`, `t_in`, `t_threshold`, `total_burned`: existing globals, `%.2f`.
- `stage_1`, `stage_2`, `stage_3`, `global`: existing bool globals.
- `bedroom`: existing int.
- `debug`: `Debug`.
- `pump`, `heater`, `valve`: `digitalRead(pump_relay)`, `digitalRead(heater_relay)`, `digitalRead(valve_relay)` (pin logic level).
- `burner`: preserve legacy telemetry semantics: `digitalRead(heater_state) == LOW ? 1 : 0`.

#### `events` topic payload (retained, page shows list)
```json
{"events":[{"t":"2026/12/31 14:05","m":"System Started"},{"t":"2026/12/31 14:06","m":"Stage 1: Starting Pump"}]}
```
- Up to `EVENT_RING_SIZE` (5) entries, oldest to newest or newest first (document which; dashboard should handle either; prefer oldest-to-newest).
- Escape `"` and `\` and control characters in `m` (implement small `jsonEscape` helper into destination buffer).
- Keep each event message <= 79 chars; timestamp <= 23 chars. Ensure total JSON < `MQTT_BUFFER_SIZE`.

#### `log` topic
- Raw bytes, not JSON. Publish chunks of up to `MQTT_LOG_CHUNK_SIZE` (512) bytes preserving raw serial text and newlines.
- Do not retain; do not include sequence headers.

#### `status` topic
- Plain text `online` (retained on connect) / `offline` (LWT retained).

#### `heartbeat` topic (not retained)
```json
{"uptime":123,"rssi":-58,"fw":"12.00","host":"oil-heater.local"}
```
- Published every `MQTT_HEARTBEAT_INTERVAL_MS` (5000 ms) while MQTT is connected, and immediately on connect. Small fixed-buffer `snprintf`; no heap.
- Dashboard tracks `lastHeartbeatAt`; if no heartbeat arrives for `MQTT_HEARTBEAT_TIMEOUT_MS` (15000 ms), mark the device as stale/unresponsive in the UI even if `status` still says `online` (e.g. broker connected but firmware stuck). Receiving a heartbeat refreshes the online badge and “last seen” age.
- No application logs on heartbeat publish (anti-feedback rule §4.7).

### 4.7 Remote serial logs — Option 1 (on-demand live + recent backlog)

Confirmed behavior: streaming is off unless the dashboard explicitly requests it. No always-on publishing, no retained log topics, no crash persistence, no USB bridge.

Flow:
- All application code uses `Log.*` instead of `Serial.*` (replace in `src/main.cpp`, `src/functions.cpp`, `src/OTA.cpp`, `src/cloud.cpp`).
- `Log.begin(115200)` must be called at the very start of setup before printing boot messages, so startup output is captured.
- `Log.write` tees to USB `Serial` and the static ring buffer (`LOG_RING_SIZE = 2048` bytes; keep as static global, no heap; do not increase without heap testing on the ESP8266).
- If the ring is full, overwrite oldest bytes (advance `readPos`); never block or allocate.
- Raw bytes are stored/sent unchanged (no device timestamp prefix). The dashboard timestamps lines on arrival (see §4.11).
- `cloudSetup`/`cloudLoop` transport diagnostics must use hardware `Serial` directly (e.g., `Serial.print("[cloud] ...")`); they are intentionally not in the remote log stream to avoid recursive log flooding.
- **Critical anti-feedback rule:** never call `Log.*` from code that runs on every MQTT publish / every log flush / every loop iteration in `cloud.cpp`. If every log chunk publish also emits a log line, the remote console enters an infinite feedback loop and exceeds the 10 msg/s limit. Cloud transport logs must use `Serial` only. Command handler/app-level messages may use `Log` because they are event-driven, not per-publish.
- Log streaming is **off by default** and on every boot. It is also cleared when a remote OTA upload starts, and the cloud loop suppresses log flush while `otaRemoteActive()`; the dashboard stops the stream before flashing. Logs during the OTA transfer are not streamed live (USB `Serial` only; visible after reboot if still in the ring).
- Web sends `logcmd` payload `ON` on console start and repeats `ON` every 15 seconds as keepalive. `ON` sets `logStreaming = true` and refreshes `lastLogKeepAlive = millis()`.
- `OFF` sets `logStreaming = false`.
- If `logStreaming` and `millis() - lastLogKeepAlive > MQTT_LOG_STREAM_TIMEOUT_MS` (30 s), set `logStreaming = false` (use `Serial` for this internal notice). Also clear `logStreaming` on MQTT disconnect.
- When `logStreaming` and connected, every `MQTT_LOG_FLUSH_INTERVAL_MS` (500 ms):
  1. `n = Log.peekLog(logChunk, MQTT_LOG_CHUNK_SIZE);`
  2. If `n > 0` and payload + topic fits `MQTT_BUFFER_SIZE` (chunk 512, topic `oilheater/heater1/log`, buffer 1024): publish raw bytes to `.../log` with retained false.
  3. If publish succeeds, `Log.consumeLog(n)`.
  4. If publish fails (buffer full/disconnected), do not consume; retry next interval.
- Backlog behavior: while streaming is off, the ring always holds the latest `LOG_RING_SIZE` bytes (oldest dropped). When `ON` arrives, the whole pending buffer is sent in <=512-byte chunks (about 4 chunks for 2 KB, ~2 s at one chunk per 500 ms), then live output continues. If the panel was closed for a long time, older output beyond the last 2 KB is gone.
- Boot coverage: logs from setup through WiFi/NTP/MQTT connect stay in the ring while disconnected. If the ring fills before the dashboard requests streaming, older boot lines are overwritten by newer ones.
- Traffic/rate limits: on-demand cap is one 512-byte chunk per 500 ms (max ~1 KB/s ≈ 3.6 MB/hour only while actively streaming). With the page closed or stream stopped, traffic is zero. Keep this cap and the 30 s timeout so the 1 GB/month EMQX free quota is never consumed continuously.
- Scope limits to preserve: same-boot RAM only; no history across ESP reset; no exception/watchdog stack traces; no ROM bootloader output; logs while WiFi is down are only recoverable if still within the 2 KB ring when streaming resumes.

### 4.8 `src/main.cpp`
- Remove `#define DEFINE_IO` and all Adafruit object creations/callbacks/`io.connect`/`io.run`/`io.statusText`.
- Keep all existing globals and `Adafruit_SSD1306 display`; remove `previousMillis_adafruit`, `period_adafruit`, `main_state`, `jsonfeed`, and any other unused legacy declarations per §4.14.
- Remove the entire Adafruit 6 s `group->set`/`group->save` sync block and `fuel->get()` call; cloud state publishing replaces them.
- Setup order:
  1. Pins, then `Log.begin(115200);` and boot messages via `Log`.
  2. Display init/icon.
  3. WiFi connect via the credential system in §4.13: `wifiPortalBegin()` mounts LittleFS, loads `/wifi.json`, and either starts AP provisioning (`Oil Heater`) when no valid credentials exist or connects in station mode with `WIFI_CONNECT_TIMEOUT_MS` (~35 s). Remove hardcoded `"Espressif"`/`"Centrino2121"` and duplicate `WiFi.disconnect()`.
  4. Once station WiFi connects, start the friendly name/DNS responder (§4.13): `MDNS.begin(MDNS_HOSTNAME)` (`oil-heater.local`), advertise ArduinoOTA/local service as applicable, and call `MDNS.update()` in `loop()`. `WiFi.hostname(MDNS_HOSTNAME)` is set before `WiFi.begin()` so router DHCP DNS can also show `oil-heater`.
  5. Configure system time for TLS certificate validation (ESP8266 BearSSL checks cert validity):
     - `configTime(0, 0, "europe.pool.ntp.org");` (or `pool.ntp.org`)
     - Wait with short timeout (e.g. up to 10 s, non-fatal) for `time(nullptr) > 1600000000` before enabling MQTT; if still invalid, MQTT TLS may fail and retry later.
     - Keep existing `timeClient.begin()` / `timeClient.update()` for display/event timestamps.
  6. `offline_mode = (WiFi.status() != WL_CONNECTED);`
  7. If WiFi connected: call `OTA()`. If offline: show "Offline Mode" on display as before. `OTA()` must not re-call `WiFi.begin()` unnecessarily (see §4.10); it can be called once when connected.
  8. Always call `cloudSetup()` (non-blocking; also initializes `otaRemoteInit`).
  9. `cloudPublishEvent("System Started");` (replaces `ifft->save`; stored in ring and published once MQTT connects). Then emit the RTC-based OTA result event if the last boot was an OTA attempt (see §4.12; e.g. `"Firmware Updated To 13.00"` or `"OTA Failed, Still 13.00"`), then clear the RTC flag.
  10. Version/status screen: replace `io.statusText()` with a local string like `WiFi OK` / `Offline` (or MQTT status); keep RGB/Oled display text behavior similar.
  11. `get_threshold();` (it now publishes an event via cloud, no direct Adafruit call).
- Loop order:
  - `ArduinoOTA.handle();`
  - `MDNS.update();` (station mode; keeps `oil-heater.local` responder alive).
  - `wifiResetButtonLoop();` (always active except while `otaRemoteActive()`; see §4.13).
  - If in AP provisioning mode: call `wifiPortalLoop()` and skip stage evaluation, `handle_button()`, cloud publishing, and control commands (outputs stay safe/off). `calc_oil()`/`timeClient.update()` may keep running read-only.
  - If `!otaRemoteActive()`: existing stage evaluation/display block and `handle_button()` run unchanged; while OTA is active, block local button/command/relay changes so the heater stays idle during flash (show "OTA..." on display if practical). `calc_oil()` and `timeClient.update()` can keep running read-only.
  - Remove Adafruit 6 s sync block; cloud state publishing is handled by `cloudLoop()`.
  - `validate_internet();` simplified: `offline_mode = (WiFi.status() != WL_CONNECTED);` (remove Google TCP connect every 30 s). Keep periodic call or use it only where needed.
  - `cloudLoop();` every iteration (outside `if (global)` so idle/off telemetry still publishes; also required while OTA is active).
  - `handle_button()` only when `!otaRemoteActive()`; keep `calc_oil()`, `timeClient.update()`.
- Ensure telemetry publishes even when `global == false` (previous Adafruit sync only ran while global; requirement is live state always visible when connected).

### 4.9 `src/functions.cpp`
- Replace every `ifft->save(x)` with `cloudPublishEvent(x)`.
- Replace `fuel->save(total_burned)` with `cloudMarkStateDirty()`; `total_burned` is published in `state`. `get_total_burned()` keeps its event and sets `total_burned=0`; mark dirty.
- Replace `espupdate->save(msg)` in `get_threshold()` with `cloudPublishEvent(msg)`.
- Replace all `Serial.print/println/printf` with `Log.*`.
- Keep control logic identical. Do not "fix" existing range comparisons as part of this migration (separate task).
- `validate_internet()`:
```cpp
void validate_internet() {
  offline_mode = (WiFi.status() != WL_CONNECTED);
}
```
- `calc_oil()` call ordering must preserve logging/events: burner state checks still call `cloudPublishEvent` with existing message content, `cloudMarkStateDirty()` at end; no blocking network calls inside.
- Guard `handle_button()` so it does nothing (and does not change relays/stages) while `otaRemoteActive()` is true; keep all existing button behavior when idle.

### 4.10 `src/OTA.cpp`
- Keep local ArduinoOTA behavior as a fallback.
- Remove `WiFi.mode(WIFI_STA)`/`WiFi.begin(...)` completely; never call `WiFi.begin()` with hardcoded credentials or restart the saved-credential connection from `OTA()`. Guard setup with `if (WiFi.status() != WL_CONNECTED) return;` so ArduinoOTA is only started when station WiFi is connected (AP provisioning mode skips it entirely).
- Replace `Serial` with `Log` for OTA status lines (not per-publish path; safe).
- Remote OTA is implemented separately in §4.12; do not mix it into `OTA.cpp`.

### 4.11 Web dashboard — `web/` static app (new)
Static single-page dashboard shell (`web/index.html`) with three hash-routed views — `#/control`, `#/settings`, `#/admin` — backed by local `styles.css` and scripts under `web/js/` (`core.js` connection/router, `control.js`, `settings.js`, `admin.js`, `app.js`). No build step, responsive (phone + desktop). **Do not load MQTT.js from an unpinned CDN URL.**

- **Views and navigation:** the header shows Control / Settings / Admin tabs and connection/device/heartbeat badges. One shared MQTT client and the in-memory password live in `core.js`, so moving between views keeps the connection without asking for the password again. Initial load opens Settings when no saved broker/username exists, otherwise Control.
- **Settings view:** all connection configuration lives here (broker URL, base topic, web username, web password, Connect/Disconnect, Forget saved info). After connecting, fields lock until Disconnect. Credentials are stored in browser `localStorage` and reconnect automatically on load; Forget saved info clears them.
- **Control view:** Device card, Telemetry, Events, command buttons, last command. No log console or firmware uploader.
- **Admin view:** device gate summary, Live Serial Console, and Firmware Update. Leaving Admin stops log streaming (publishes `OFF`). Leaving Admin while an OTA upload is active prompts for confirmation and aborts the upload if confirmed. Admin is a UI grouping only; the broker web credentials remain the access control boundary.
- Preferred: vendor MQTT.js locally in `web/vendor/mqtt.min.js` copied from a pinned release (record the exact version in a comment/README) and load it same-origin:
```html
<script src="vendor/mqtt.min.js"></script>
```
- If a CDN is used, pin an exact version and include Subresource Integrity (`integrity="sha384-..."` + `crossorigin="anonymous"`); never use a floating `latest` URL. No other third-party scripts/analytics/fonts that can observe credentials or logs.

Requirements:
- Dark, clean responsive UI; may reuse the visual style from `C:\Users\Majd Shwikani\Documents\PlatformIO\Projects\Lumina\Webpage\index.html` (cards, status badges, CSS variables), but keep the Oil-Heater control set.
- Treat all MQTT payloads (`state`, `events`, `log`, `ota_status`) as untrusted text: render via `textContent`/DOM nodes, never `innerHTML`/`eval`; wrap `JSON.parse` in try/catch; cap message/field lengths. Log/event text must never be able to inject HTML/JS or steal entered credentials.
- Connection panel (Settings view; editable to change broker after Disconnect, and reachable via the `#/settings` deep link):
  - Broker URL: empty input with placeholder `wss://<emqx-host>:8084/mqtt`; do **not** hardcode or prefill the real EMQX host in public page source.
  - Base topic (default `oilheater/heater1`)
  - Web username (e.g. `oilheater-web`)
  - Web password (`type="password"`, `autocomplete="off"`)
  - Connect/Disconnect button; show connection errors clearly without echoing the password.
  - Keep broker URL/topic/username in JS memory; optionally save only those non-secret fields in `localStorage`. **Never store the password in `localStorage`, `sessionStorage`, cookies, URL/hash/query, DOM attributes, console logs, or downloaded files.** Clear the password from memory on disconnect/pagehide.
  - Never include entered credentials or broker URL values in `console.log`, error text sent to the page, or telemetry.
- MQTT client:
  - `clientId = "oilheater-web-" + random`
  - `clean: true`, `keepalive: 30`, `reconnectPeriod: 5000`, protocol `wss`.
   - On connect:
      - subscribe to `base/state`, `base/status`, `base/events`, `base/heartbeat`, `base/log`, `base/ota_status`.
      - parse retained `state` and `events` JSON; update UI.
      - `status` payload sets online/offline badge.
   - On message:
     - `state` -> update temps, threshold, fuel, stages, relay/burner indicators, fw/ip/host/rssi/uptime.
     - `events` -> render event list (time + message).
     - `status` -> online/offline badge; when offline, keep last state visible but clearly mark stale/offline.
     - `heartbeat` -> record `lastHeartbeatAt`; display device “Online / connected” with “last heartbeat Ns ago”. Start/refresh a JS timeout (`MQTT_HEARTBEAT_TIMEOUT_MS` ~15 s); if no heartbeat arrives within that window, show “stale / not responding” even if `status` is still `online` and MQTT socket is up. Heartbeat is non-retained, so require a fresh one after page load/reconnect.
     - `log` -> append raw text to console `<pre>`; cap stored lines (~2000) to avoid browser memory issues; auto-scroll unless paused.
     - `ota_status` -> drive the Firmware Update card progress/status (§4.12).
   - Device identity UI: use `state.host` (`oil-heater.local`) as the friendly device name/link where applicable; show `state.ip` as secondary info only (mDNS `.local` may not resolve from outside the LAN, so dashboard still works remotely over MQTT).
- Controls (Control view) — publish raw command string to `base/cmd`:
  - System ON (`ON`), System OFF (`OFF`), Force Shutdown (`FSHUT`) with confirm dialog, Pump/Solenoid ON (`SOL ON`), Pump/Solenoid OFF (`SOL OFF`), Valve UP (`UP`), Valve DOWN (`DOWN`), Show Temp (`SHOW TEMP`), Bedroom / Stage 3 (`3`), Display On (`Display On`), Display Off (`Display Off`), Debug On (`Debug On`), Debug Off (`Debug Off`), Reboot (`reboot`) with confirm dialog.
  - Show last command sent / timestamp; disable/confirm dangerous actions when broker disconnected.
- Live Serial Console in the Admin view (Option 1 — on-demand only):
  - Buttons: Start/Stop Log Stream, Pause/Resume, Clear, Copy, Download `.txt`.
  - Console starts idle; do **not** automatically publish `ON` when the page loads. User must click Start.
  - Start: publish `ON` to `base/logcmd`; repeat `ON` every 15 s (keepalive); Stop: publish `OFF` and stop timer.
  - On `pagehide` / `beforeunload`: publish `OFF` (best effort; device also times out after 30 s).
  - If MQTT disconnects: stop keepalive timer, mark stream inactive (device also clears streaming on MQTT disconnect and 30 s timeout). If the page reconnects while the user wants streaming, require a fresh Start click for clarity.
  - While streaming, UI must clearly indicate "Streaming"; otherwise "Idle".
  - Handle chunked text correctly: MQTT `log` chunks are arbitrary byte boundaries, not line boundaries. Keep a `lineBuffer` in JS; split on `\n` (strip trailing `\r`), render only complete lines, and keep the remainder until the next chunk; flush remainder on Stop/Clear. On new stream start, clear previous lineBuffer/output.
  - Timestamps: prefix each rendered complete line with browser-local receive time `[HH:MM:SS]` in a separate visual span/column. Do not modify the raw text stored for copy/download if keeping raw is simpler; if download includes timestamps, clearly note they are receive times, not device emission times. Backlog lines all receive the time the stream started and are labeled as backlog/earlier if practical.
  - Preserve raw serial format for lines (including messages like `Temperatures -> Sun: ...`); auto-scroll unless paused. Cap console history (~2000 lines or ~100 KB) to avoid browser memory growth; drop oldest displayed lines when capped. Copy/Download exports the retained console text as `.txt`.
  - Events panel is separate from the live console: retain last 5 device-timestamped events from `base/events`; console shows raw Serial stream only.
- On-demand Firmware Update card in the Admin view (details in §4.12): file picker for `firmware.bin`, size display, Flash button with confirmation, progress bar/status, Cancel button; disabled while disconnected/offline or when `state` shows the heater is active (`global`, `stage_1/2/3`, `burner`). Never auto-flash; user must select a file and click Flash each time. Stop log streaming / disable controls while an OTA upload is active; keep the tab open (~30–90 s) and show upload failures/timeouts clearly. After `DONE`, wait for reconnect and show new `state.fw`.
- Deployment security:
  - **Public GitHub Pages requires a public repo. Never push the main Oil-Heater repo (or its history) to a public Pages repo.** Create a dedicated, sanitized repo containing only `web/` static assets (`index.html`, vendored `mqtt.min.js`, optional CSS/icons) — no `include/config.h`, no `include/secrets.h`, no `.pio/`, no `firmware.bin`, no existing `.bin` files (`11.52.ino.d1_mini.bin`, `Oil_Heater_V_11.5.ino.d1_mini.bin`), no build logs, no docs with credentials. Never add secret values to that repo at any point in its history.
  - Preferred if keeping source private: deploy `web/` to **Cloudflare Pages** via direct upload (or a private build) so only static files are published. Do not rely on obscurity; broker auth/ACL is the real access control.
  - GitHub Pages cannot enforce page-level authentication; anyone can view the UI/JS. That is acceptable only because no credentials are in it. Optional defense-in-depth: put the Cloudflare Pages site behind **Cloudflare Access** (free Zero Trust tier, email login) so even the dashboard UI is private; this is not a substitute for broker auth/ACL.
  - Enable **2FA** on the GitHub/Cloudflare account and limit who can push/deploy. If an attacker can edit the Pages repo, they can tamper with the page to capture your credentials when you next use it.
  - Serve only over HTTPS; browsers must connect with `wss://...:8084/mqtt` (no `ws://`, no mixed content). GitHub Pages/Cloudflare Pages provide HTTPS; verify no HTTP fallback.
  - Avoid third-party analytics/fonts/scripts; vendor MQTT.js. Add a restrictive Content-Security-Policy meta tag where practical (at minimum no untrusted script origins; keep `connect-src` limited to `wss:`), but do not rely on CSP as primary auth.
- Test that credentials are not present anywhere in HTML/JS, and verify the public Pages repo contains only public static assets (no firmware/config/old `.bin`/secrets in current tree or history).

### 4.12 Remote firmware update — on-demand MQTT upload

Confirmed behavior: the device updates **on demand** when the user selects a new `firmware.bin` in the dashboard and clicks Flash. There is no firmware URL hosting, no GitHub/HTTP pull, no boot-time/periodic version check, no automatic flashing, and no extra credentials. The browser streams the binary through the existing authenticated EMQX TLS connection; no PC/ESP shared network is required.

New files:
- `include/ota_remote.h` + `src/ota_remote.cpp`: OTA state machine, binary parsing, CRC32, `Update` writes, timeout, RTC result tracking.
- No new PlatformIO dependency: `Updater`/`Update` is built into the ESP8266 Arduino core.
- `cloud.cpp` owns topics/MQTT publishing and routes `.../ota` payloads; `ota_remote.cpp` does not call `Log` per chunk/publish (use hardware `Serial` for OTA transport diagnostics to preserve the anti-feedback rule).

Minimal API:
```cpp
void otaRemoteInit(void (*statusPublisher)(const char*));
void otaRemoteHandlePacket(const uint8_t* payload, unsigned int len);
void otaRemoteLoop();
bool otaRemoteActive();
```
`cloudPublishOtaStatus(const char* status)` publishes ASCII status to `.../ota_status` with retained=false (never retain).

#### Wire protocol

`.../ota` (web -> device, binary, little-endian integers):

| Type | Payload |
|---|---|
| `0x01` START | `0x01` + `uint32 size` + `uint32 crc32` (9 bytes total) |
| `0x02` DATA | `0x02` + `uint32 offset` + `1..OTA_CHUNK_SIZE` data bytes (5..905 bytes total) |
| `0x03` ABORT | `0x03` (1 byte) |

`.../ota_status` (device -> web, ASCII text, <= 64 bytes):
- `READY <size>` — START accepted, flash write area prepared.
- `ACK <offset>` — cumulative bytes written so far.
- `DONE <size>` — all bytes written, CRC verified, `Update.end()` succeeded; device is about to reboot.
- `ERROR <reason>` — failed (e.g. `busy`, `heater active`, `size invalid`, `begin failed`, `write failed`, `crc mismatch`, `timeout`, `disconnected`).
- `ABORTED` — user sent ABORT.

CRC32 is standard IEEE/zlib (poly `0xEDB88320`, init `0xFFFFFFFF`, final XOR `0xFFFFFFFF`); implement identically in firmware and dashboard JS.

Packet sizing: topic `oilheater/heater1/ota` (21 chars) + MQTT header/topic length (~6) + max payload 905 = ~932 bytes, fitting existing `MQTT_BUFFER_SIZE = 1024`. `OTA_CHUNK_SIZE = 900` (protocol/data bytes). `mqttCallback` branches on the `.../ota` topic before its 64-byte text copy and passes raw payload to `otaRemoteHandlePacket`.

#### Device behavior

`START`:
1. If another OTA is active: reply `ERROR busy`; ignore.
2. Safety gate: accept only when heater is idle: `!global && !stage_1 && !stage_2 && !stage_3 && digitalRead(heater_state) == HIGH` (burner off, based on legacy burner semantics). Otherwise reply `ERROR heater active` and make no changes. The dashboard shows the same check, but firmware is authoritative.
3. Stop log streaming (`logStreaming = false`), block command/local button changes while active, show an OTA message on the display if practical.
4. Validate `size > 0 && size <= OTA_MAX_FIRMWARE_SIZE && size <= ESP.getFreeSketchSpace()`. Reject with `ERROR size invalid` if not. Current sketch is ~470 KB; 4m1m sketch slot is ~1 MB, so larger builds are rejected. Leave substantial margin and test `ESP.getFreeSketchSpace()`.
5. Force pump/heater/valve outputs to their safe/off logic levels (same OFF levels as FSHUT) before flashing; keep them there while OTA is active.
6. Save OTA-attempt marker + previous version string to RTC user memory (`ESP.rtcUserMemoryWrite`, slot 0, small fixed struct with magic e.g. `0x4F544131`, no heap), initialize CRC32 and received=0, call `Update.begin(size)`. If `Update.begin` fails: clear marker, reply `ERROR begin failed`.
7. Publish retained event `"OTA Update Started"` (or similar <=79 chars) and reply `READY <size>`; set `otaActive = true`.

`DATA`:
- Require `otaActive`; otherwise reply `ERROR not ready` (or ignore safely).
- Validate length (`>= 5`, data length `1..OTA_CHUNK_SIZE`) and `offset + dataLen <= size`; malformed -> abort with `ERROR`.
- If `offset < otaReceived`: duplicate/retransmit (e.g. lost ACK). Ignore bytes and schedule `ACK <otaReceived>`; do not rewrite old data.
- If `offset > otaReceived`: gap (lost packet or browser ahead). Do not write; schedule `ACK <otaReceived>` so the browser resends from the acknowledged offset. (For offset+len beyond expected, just report current ACK.)
- If `offset == otaReceived`: call `Update.write(payload+5, dataLen)`; require return == `dataLen`, else abort with `ERROR write failed`. Update CRC32 over received bytes, `otaReceived += dataLen`.
- ACK batching: set `ackPending`; reply with cumulative `ACK <otaReceived>` when `chunksSinceAck >= OTA_ACK_INTERVAL_CHUNKS` (2), or `millis() - lastAckMs >= OTA_ACK_INTERVAL_MS` (250 ms), or on completion/error. `otaRemoteLoop()` flushes pending ACK/status and enforces timeout. This keeps device publishes well under the 10 msg/s EMQX limit.
- When `otaReceived == otaSize`: compare computed CRC32 with START's CRC32. Mismatch -> `Update.abort()`, `ERROR crc mismatch`, event `"OTA Update Failed: CRC"`. Match -> require `Update.end()` success (otherwise `ERROR end failed`); publish `DONE <size>` and retained event `"OTA Update Applied, Restarting"`; service `mqttClient.loop()`/short delay (~300–500 ms) so messages leave, then `ESP.restart()`.

`ABORT` / failures:
- ABORT payload, timeout (`millis() - lastOtaRx > OTA_TIMEOUT_MS` = 15 s), MQTT disconnect while active, or any write/validation error -> call `Update.abort()`, release OTA state, keep old firmware, publish `ERROR <reason>`/`ABORTED` if connected, and publish retained event `"OTA Update Failed"` (or reason). The event stays dirty and is published on reconnect if offline. Mark state dirty and resume normal cloud state/log/control behavior.
- While `otaRemoteActive()`: `cloudLoop` skips periodic state/events and log-stream flushing (only OTA status/ACK traffic); `mqttCallback` ignores `cmd`/`logcmd`; local `handle_button()` and relay/stage changes are blocked. Local control resumes on abort/failure; reboot resumes normal operation on new firmware.
- Do not use `Log.*` for per-chunk / per-ACK / per-loop OTA diagnostics; use hardware `Serial` only so the remote log ring/topics are not flooded. Event-driven start/failure events may use `cloudPublishEvent`.

RTC result after reboot:
- `main.cpp` setup reads the RTC marker after `cloudSetup()`; if magic is valid and `oldVersion` was stored: if current `prog_version` differs from oldVersion, publish `"Firmware Updated To <fw>"`; otherwise `"OTA Finished (version unchanged)"`. Clear marker. This tells the dashboard whether the uploaded firmware actually booted.

#### Dashboard uploader (Admin view in `web/index.html` + `web/js/admin.js`)

- **Firmware Update card:** `<input type="file" accept=".bin">`, selected filename + size, **Flash Firmware** button with confirm dialog ("Heater must be OFF. Flash <file>? Device will reboot; keep this tab open."), progress bar/percent/bytes, status line, **Cancel** button. Disable Flash when MQTT disconnected/status offline or last `state` shows heater active (`global`, `stage_1/2/3`, `burner != 0` → tell user to turn it off). Never auto-select or auto-send; flashing starts only after explicit file selection + click.
- On Flash: stop log stream first (publish `OFF` to `logcmd`, stop keepalive); subscribe already active to `base/ota_status`; read file as `ArrayBuffer`; reject empty or > `1048576` bytes (warn/disable; device also enforces); compute CRC32.
- Publish START (`0x01` + size LE + crc LE) to `base/ota`; wait for `READY <size>` with ~10 s timeout; show errors.
- Chunk upload loop:
  - `acknowledgedOffset = 0`, `sentOffset = 0`, window = 4 chunks, min publish interval 125 ms (<= 8 msg/s, safely below EMQX 10 msg/s per client; device ACKs are also throttled).
  - Build DATA packet: `0x02` + LE offset + bytes slice from file; publish as Uint8Array with QoS 0/retain false while `sentOffset - acknowledgedOffset < window * OTA_CHUNK_SIZE` and `sentOffset < size`.
  - On `ACK <offset>`: if offset advances, update `acknowledgedOffset`, progress bar, and trim/resend window. If no ACK or device ACKs a lower offset, resend from `acknowledgedOffset` (up to a few retries, then fail).
  - On `ERROR`/`ABORTED` or MQTT disconnect while uploading: stop upload, show error, allow retry. Do not keep sending.
  - Cancel: publish ABORT (`0x03`), stop loop, show aborted.
- On `DONE <size>`: stop sending, show "Update complete — device restarting"; disable Flash until device reconnects/status online; clear upload state; when new `state` arrives show `fw`. If reconnect never happens, show failure guidance (power/cycle or local USB recovery).
- While upload is active, disable other control buttons and log streaming.
- Keep everything client-side static; no firmware is uploaded to any third-party host.

#### Limits and operational notes

- Typical firmware ~470 KB → `ceil(470000/900) ≈ 523` DATA chunks; at ~8 msg/s ≈ 65 s minimum plus ACK latency (expect ~1 minute). Keep the browser tab open and phone screen awake; timeout is 15 s without OTA traffic.
- Traffic per update ≈ 0.5 MB (negligible vs 1 GB/month free quota); EMQX per-client limits (10 msg/s, 1 MB message) are respected by 900-byte chunks and throttled status.
- No A/B rollback: if power is lost during `Update.end()`/flash, the device may require local USB flashing. Do not flash on unstable power; stable WiFi/broker connection is required. If upload aborts before `Update.end()`, old firmware stays bootable.
- The dashboard web user can now flash firmware; protect `oilheater-web` credentials like any admin account. No arbitrary URL/token is accepted; only the binary stream on the authenticated broker is flashed. MQTT TLS protects transport; CRC32 catches corruption (not malicious firmware); `Update` validates image/header/size.

### 4.13 WiFi credential provisioning portal and reset button

Problem: WiFi credentials are currently hardcoded in `include/config.h` (`WIFI_SSID`/`WIFI_PASS`), `src/main.cpp`, and `src/OTA.cpp`. They must be removed from source/firmware and entered at runtime.

Reference implementation pattern: Lumina's config portal (`C:\Users\Majd Shwikani\Documents\PlatformIO\Projects\Lumina\Lumina-Mini\src\web_config_portal.cpp` and `setup_utils.cpp`) uses an open AP web form, `SPIFFS` `/config.json`, and `ESP.restart()` after save. Oil-Heater follows the same pattern using `LittleFS` + `ESP8266WebServer` + `DNSServer` (all built into the ESP8266 core).

#### Files
- `include/wifi_portal.h` + `src/wifi_portal.cpp` (new): LittleFS config load/save/clear, AP captive portal, station connect helper, and 5-toggle reset detector.
- Minimal API:
```cpp
void wifiPortalBegin();       // mount FS, load creds, start AP portal or connect STA
void wifiPortalLoop();        // serve AP web/DNS while provisioning
void wifiResetButtonLoop();   // detect 5 on/off cycles on main_switch
bool wifiPortalActive();      // true while in AP provisioning mode
bool wifiPortalConnected();   // true if station WiFi is connected
```
- `include/config.h`: add constants from §4.2 (`AP_SSID`, `WIFI_CONFIG_PATH`, `WIFI_CONNECT_TIMEOUT_MS`, `WIFI_RESET_*`, `WIFI_BUTTON_DEBOUNCE_MS`); remove `WIFI_SSID`/`WIFI_PASS`.
- `platformio.ini`: add `bblanchon/ArduinoJson` only for `/wifi.json` serialization/parsing in the portal. `LittleFS`, `ESP8266WebServer`, `DNSServer`, `ESP8266WiFi` need no dependency.

#### Credential storage
- Store `{"wifi_ssid":"...","wifi_password":"..."}` in LittleFS `/wifi.json` (same field names as Lumina's `/config.json`).
- `wifiPortalBegin()`:
  1. `LittleFS.begin()` (format on first use if needed; non-fatal log on failure).
  2. Load `/wifi.json`; validate SSID non-empty. Missing file, parse error, or empty SSID → start AP provisioning.
  3. Saved credentials present → `WiFi.mode(WIFI_STA)`, `WiFi.persistent(false)`, `WiFi.setAutoReconnect(true)`, `WiFi.begin(ssid, pass)`, wait up to `WIFI_CONNECT_TIMEOUT_MS` (~35 s) like the existing boot loop. On success continue normal setup. On failure keep the saved credentials, set `offline_mode = true`, and continue existing offline behavior (local heater control still works; auto-reconnect can recover later). Do **not** erase saved credentials on failed connect; the 5-toggle reset is the recovery path.
- On save, write to a temp file then rename/replace `/wifi.json` to avoid a truncated config on power loss. Trim SSID; reject empty SSID with HTTP 400. Allow an empty password for open networks; the form uses `type="password"` and does not echo it back.
- Do not log the password via `Log` or `Serial`; log only `"WiFi credentials saved"`/`"WiFi config cleared"`.
- Credentials are stored unencrypted in flash like Lumina; physical access to the device can read them. Acceptable for this device; do not commit `/wifi.json` or provisioned credentials anywhere.

#### AP provisioning mode
- AP SSID: exactly `Oil Heater` (open network, no password; `WiFi.softAP(AP_SSID)`).
- Start captive portal: `WiFi.mode(WIFI_AP)`, `WiFi.softAPConfig(192.168.4.1, 192.168.4.1, 255.255.255.0)`, `WiFi.softAP(AP_SSID)`, `DNSServer` redirecting all hosts to `192.168.4.1`. Use `ESP8266WebServer server(80)`.
- Routes:
  - `GET /` → single responsive dark page matching the Lumina portal style: title “Oil Heater – WiFi Setup”, SSID input, password input, optional “Scan” list (`WiFi.scanNetworks()` via `/scan` JSON, or a simple dropdown populated on load), **Save & Restart** button, status area. Serve HTML from PROGMEM/flash to avoid RAM `String` copies where practical.
  - `POST /save` (form-urlencoded `wifi_ssid`, `wifi_password`): validate SSID non-empty; save `/wifi.json`; reply `{"success":true}`; `delay(500–1000)` then `ESP.restart()`.
  - `GET /scan` → JSON array of visible SSIDs/RSSI (optional but useful; limit list length).
  - `onNotFound` → redirect `http://192.168.4.1/` for captive portal behavior; unknown POST returns 404.
- While `wifiPortalActive()`: display “WiFi Setup” / “Oil Heater” / “192.168.4.1” on the OLED, force pump/heater/valve outputs to safe/off levels, skip stage evaluation, cloud loop, `handle_button()`, and MQTT commands. Keep `wifiPortalLoop()` non-blocking enough to allow `wifiResetButtonLoop()` and display updates.
- Stay in AP mode until credentials are saved and the device restarts; no automatic portal timeout that could strand a fresh device. If LittleFS mount fails, still start AP mode and report an error page on save failure.
- After save + reboot, normal boot loads `/wifi.json`, connects in station mode, then runs existing §4.8 setup (NTP, `OTA()`, `cloudSetup()`, etc.).

#### Manual 5-toggle reset
- Reuse the existing manual button `main_switch` (`D5`): HIGH = pressed/ON, LOW = released/OFF (same polarity as `handle_button()`).
- `wifiResetButtonLoop()` in `loop()` every iteration, independent of `ignore_but`, `offline_mode`, `global`, and AP/STA mode; skip while `otaRemoteActive()`.
- Debounce with `WIFI_BUTTON_DEBOUNCE_MS` (50 ms). Count completed HIGH→LOW cycles; each cycle = one on+off toggle. Keep a rolling window: if the 5th complete cycle occurs within `WIFI_RESET_WINDOW_MS` (10 s) of the first cycle, trigger reset; if the window expires, reset the count to 0.
- On trigger:
  1. Force pump/heater/valve outputs to safe/off levels (same as FSHUT / OTA safe state).
  2. Log `"WiFi credentials reset by button"` via `Log` (no secrets).
  3. Delete `/wifi.json` (`LittleFS.remove(WIFI_CONFIG_PATH)`), verify removed; also clear ESP8266 SDK WiFi storage with `WiFi.disconnect(true, true)` / `ESP.eraseConfig()` so no old station credentials persist. Do not erase the sketch.
  4. `delay(200)` for display/log, then `ESP.restart()`. Since `/wifi.json` is gone, the next boot enters AP provisioning mode automatically.
- Normal single press/release behavior in `handle_button()` must remain unchanged. Rapid toggling may briefly execute normal on/off actions for early cycles; once reset triggers, outputs are forced safe off before restart. Optional refinement: after 2 rapid cycles within the window, suppress further normal button actions until the window expires.

#### Friendly local DNS name (mDNS / hostname)
- Goal: users should be able to use a name like `oil-heater` instead of remembering/typing the device IP address.
- Use `MDNS_HOSTNAME "oil-heater"` from `include/config.h`; include `<ESP8266mDNS.h>` (built into the ESP8266 core; no dependency).
- Station mode:
  - Before `WiFi.begin()`, call `WiFi.hostname(MDNS_HOSTNAME)` so the router's DHCP/DNS may expose `oil-heater`.
  - After WiFi connects, call `MDNS.begin(MDNS_HOSTNAME)` and keep it serviced with `MDNS.update()` in `loop()` (see §4.8). Local clients can use `http://oil-heater.local` (and ArduinoOTA/local services) instead of `192.168.x.x`.
  - Do not block setup if `MDNS.begin()` fails; log a warning and continue with IP fallback. mDNS only resolves on the same LAN from mDNS-capable clients (Windows 10+, macOS, iOS, Android; older Windows may need Bonjour). The dashboard still works remotely over MQTT and shows both `host` (`oil-heater.local`) and `ip` for fallback.
- AP provisioning mode:
  - Configure `DNSServer` to answer `oil-heater.local` (and all other hostnames for captive portal) with `192.168.4.1`; the portal is reachable at `http://oil-heater.local` with `http://192.168.4.1` as fallback. Show `oil-heater.local` on the OLED setup screen and portal page.
  - Do not run station mDNS while in AP mode; `DNSServer` handles the portal name.
- Advertising local services is optional; if added, keep ports matching actual listeners (e.g. ArduinoOTA). Never expose the MQTT broker/admin page via mDNS.
- The `state` MQTT payload includes `"host":"oil-heater.local"` so the dashboard/user sees the friendly name; `ip` remains available as fallback.

#### Integration notes
- `src/main.cpp` setup: call `wifiPortalBegin()` where the hardcoded `WiFi.begin("Espressif", ...)` block was; if `wifiPortalActive()` show the setup screen and do not proceed with NTP/OTA/cloud until restarted. If station connected or offline mode, proceed as in §4.8 (including `MDNS.begin(MDNS_HOSTNAME)` after station connect). In `loop()`, call `wifiPortalLoop()`, `MDNS.update()`, `wifiResetButtonLoop()`, and gate control/cloud on `!wifiPortalActive()` as in §4.8.
- Do not call `WiFi.begin()` anywhere else (`OTA.cpp`, cloud code). `validate_internet()` still just checks `WiFi.status()`.
- Remove old WiFi SSID/password from `include/config.h`, `include/secrets.example.h`, and any source literal; update `.gitignore` if `/wifi.json` could ever be generated in the repo (unlikely, it lives on flash).
- Note: existing `.bin` files and git history may still embed the old hardcoded WiFi credentials; keep the §6 rotation/cleanup requirement.

### 4.14 Dead code and legacy cleanup

Strip `ifft` and all Adafruit IO / unused legacy logic as part of this migration. This is cleanup only: do not change heater control logic, device behavior, pin assignments, relay/valve/pump/heater actions, thresholds, timing, display behavior, or local button semantics while cleaning up. When dead code is removed, the remaining control paths must behave exactly as before.

Required removals:
- Delete `src/adafruit.cpp` (all `ifft->save(...)` event calls are migrated to `cloudPublishEvent(...)` with the same message strings in `cloudHandleCommand`/`functions.cpp`; do not drop event functionality).
- Remove all Adafruit IO objects, pointers, macros, and includes: `group`, `master`, `jsonfeed`, `espupdate`, `fuel`, `ifft`, `#define DEFINE_IO`, `AdafruitIO_WiFi.h`, `AdafruitIO_Group`, `AdafruitIO_Feed`, `AdafruitIO_Data`, and the `adafruit/Adafruit IO Arduino` dependency.
- Remove unused feed handlers and their prototypes from `include/main.h`: `handlet_com`, `handlet_sun`, `handlet_in`, `handlet_thre`, `handlefuel` (also remove commented `temp_threshold` feed lines).
- Remove dead Adafruit sync/telemetry code from `src/main.cpp`: `period_adafruit`, `previousMillis_adafruit`, `group->set(...)`, `group->save()`, `fuel->get()`, `io.statusText()`, and legacy `io.*` status/connect callbacks.
- Remove unused globals/constants/declarations identified by inspection/grep: `main_state`, `jsonfeed`, and any other referenced-nowhere legacy variables/helpers. Replace legacy `espupdate->save(msg)` with `cloudPublishEvent(msg)` and `fuel->save(...)` with `cloudMarkStateDirty()` (state telemetry).
- Remove obsolete comments and dead code left behind by the Adafruit removal; keep code style consistent with the existing project (2-space indentation, minimal comments).

Keep (do not strip):
- `heater`/`sun` bitmaps, `logo`/`display_icon()` (used by display code), `bedroom` (preserves `3` command behavior), `Debug`, oil calculation/event logic, local button behavior, and ArduinoOTA fallback.
- `getdate()`/`gettime()` used for event timestamps, `get_threshold()`/`get_total_burned()` events via cloud.

Validation:
- `pio run -e d1_mini` succeeds after cleanup.
- `grep`/`rg` in `src/` and `include/` finds no `AdafruitIO`, `ifft`, `fuel->`, `espupdate`, `jsonfeed`, `main_state`, `previousMillis_adafruit`, `period_adafruit`, `handlet_`, or `handlefuel` references.
- Verify firmware behavior is unchanged for local control and that events still appear with the legacy message strings.

---

## 5. EMQX Console setup (manual steps for user; document in README or comments, do not automate)

1. Create free EMQX Cloud account -> create Serverless deployment. Set **spend limit = 0**; no credit card.
2. From deployment Overview copy:
   - MQTT host (e.g. `xxxx.ala.eu-central-1.emqxsl.com`)
   - Ports: `8883` MQTT/TLS (ESP), `8084` WebSocket/TLS (`wss://host:8084/mqtt`)
   - Download CA certificate (PEM) -> paste into `include/secrets.h` `MQTT_CA_CERT`.
3. Access Control -> Authentication:
   - Add user `oilheater-device` with strong password (firmware).
   - Add user `oilheater-web` with strong password (dashboard).
4. Recommended Authorization (ACL) in Access Control -> Authorization:
   - Username `oilheater-device`:
     - Publish Allow: `oilheater/heater1/state`
     - Publish Allow: `oilheater/heater1/events`
     - Publish Allow: `oilheater/heater1/status`
     - Publish Allow: `oilheater/heater1/heartbeat`
     - Publish Allow: `oilheater/heater1/log`
     - Publish Allow: `oilheater/heater1/ota_status`
     - Subscribe Allow: `oilheater/heater1/cmd`
     - Subscribe Allow: `oilheater/heater1/logcmd`
     - Subscribe Allow: `oilheater/heater1/ota`
   - Username `oilheater-web`:
     - Subscribe Allow: `oilheater/heater1/state`
     - Subscribe Allow: `oilheater/heater1/status`
     - Subscribe Allow: `oilheater/heater1/heartbeat`
     - Subscribe Allow: `oilheater/heater1/events`
     - Subscribe Allow: `oilheater/heater1/log`
     - Subscribe Allow: `oilheater/heater1/ota_status`
     - Publish Allow: `oilheater/heater1/cmd`
     - Publish Allow: `oilheater/heater1/logcmd`
     - Publish Allow: `oilheater/heater1/ota`
   - All Users: Topic `#`, Action `Publish & Subscribe`, Permission `Deny` (fallback deny; EMQX matches user-specific allow rules first). Verify with MQTTX Web before relying on it.
5. Test with MQTTX Web:
   - Connect `wss://<host>:8084/mqtt` with `oilheater-web` credentials; verify subscribe/publish works.
   - If browser rejects TLS, verify EMQX endpoint/CA; do not use insecure workaround in dashboard code.
6. Note free-tier limits (1M session minutes, 1 GB traffic/month; 30-day idle stop).

---

## 6. Security and secrets hygiene

Threat model: the dashboard is static and may be hosted on a **public** URL/repo, so assume anyone can read all HTML/JS. The ESP8266 is on a remote network and reachable only through EMQX. The only secrets are the WiFi password, MQTT device password, MQTT web password, and the firmware binary (which embeds WiFi/MQTT credentials). Security must come from broker authentication + topic ACLs + TLS + careful client/repo hygiene — not from hiding the page URL/code.

### Secrets and repository hygiene
- Never commit `include/secrets.h`; ensure `.gitignore` includes it before creating real credentials. `.gitignore` is a safety net, not permission to stage secrets.
- WiFi credentials are not compiled into firmware anymore: they live in on-device LittleFS `/wifi.json`, entered through the `Oil Heater` AP portal (§4.13). Do not commit `/wifi.json`, do not add `WIFI_SSID`/`WIFI_PASS` back to `secrets.h`/`config.h`, and do not log WiFi passwords. The portal AP is open only for provisioning; once saved, credentials persist in flash (unencrypted; physical access can read them).
- `include/secrets.example.h` must contain only placeholders and MQTT settings (no WiFi credentials).
- Keep the main Oil-Heater repo private (or at least never publish it). It contains `include/config.h` credentials, git history, and possibly old firmware `.bin` files (`11.52.ino.d1_mini.bin`, `Oil_Heater_V_11.5.ino.d1_mini.bin`) that may embed old WiFi/Adafruit credentials. Do not upload any `.bin`, `include/secrets.h`, `include/config.h`, `.pio/`, or credential-bearing docs to a public Pages repo.
- Remove the old Adafruit IO username/key from `include/config.h`; **revoke/rotate that Adafruit key** in the Adafruit account (it is already in git history). Also rotate the old WiFi password if it was committed in public/shared history.
- For public hosting, prefer a dedicated sanitized Pages repo containing only `web/` assets (`index.html`, vendored `mqtt.min.js`, optional CSS/icons), or use Cloudflare Pages direct upload so the source repo stays private. Verify the public repo's **current tree and git history** contain no secrets/firmware.

### Broker authentication and authorization
- EMQX must require username/password auth for all connections (no anonymous access; verify anonymous/none credentials are rejected).
- Use long random, distinct passwords for `oilheater-device` and `oilheater-web`; never reuse the WiFi password or each other's password. Rotate if a device/browser/token is lost or a repo/page is exposed.
- Apply the ACLs from §5 exactly and verify them with MQTTX: `oilheater-device` only publishes `state/events/status/log/ota_status` and only subscribes `cmd/logcmd/ota`; `oilheater-web` only publishes `cmd/logcmd/ota` and only subscribes `state/status/events/log/ota_status`; All Users `#` deny fallback. Test that the web user **cannot** publish `state`/`status`/`events`/`ota_status` and the device user **cannot** publish `cmd`/`logcmd`/`ota`.
- Treat `oilheater-web` credentials as admin: an authorized web user can turn the heater on/off, shut it down, change valve/display/debug, reboot, and flash firmware/OTA. There is no server-side role separation on a static page.
- Do not hardcode the real EMQX host/user/password in public HTML/JS. Host/topic entry by the user is acceptable; the host is not a secret but avoids advertising it. Strong auth/ACL remains required even if the host is known.

### Client-side and supply-chain protection
- Password handling in the dashboard: in-memory only; never in `localStorage`/`sessionStorage`/cookies/URL/query/hash, DOM attributes other than the password input itself, console logs, or downloaded files. Clear it on disconnect/pagehide. `autocomplete="off"` and `type="password"` on the input.
- No `console.log` of credentials; sanitize error messages so auth failures never echo the password.
- Treat all MQTT payloads as untrusted: render state/events/log/ota_status using `textContent`/DOM nodes, never `innerHTML`/`eval`; cap lengths; catch JSON parse errors.
- Vendor MQTT.js at a pinned version in `web/vendor/mqtt.min.js` (same origin). If using a CDN, pin exact version + SRI `integrity` + `crossorigin`; never load floating `latest` scripts. No analytics, third-party fonts, or other external scripts that could read credentials.
- Restrictive CSP meta tag where practical (no untrusted script origins; `connect-src` limited to `wss:`); do not rely on CSP as primary auth.
- Protect the GitHub/Cloudflare account with 2FA and limit deploy rights: someone who can edit the public page can add credential-phishing/tampering code for the next visit. If the page source is public, review deployed changes; optionally host only for yourself or use Cloudflare Access (email login) as defense-in-depth.
- GitHub Pages cannot make the page itself private; if the UI must be private, use Cloudflare Access/Pages or host locally; broker auth/ACL still remains mandatory.

### Transport and device security
- No arbitrary command execution is possible beyond existing command list; validate payload length/content in `mqttCallback`; reject oversized/malformed packets.
- Do not add `WiFiClientSecure::setInsecure()`; verify certificates with EMQX CA for MQTT (and no external HTTP update URLs).
- Browser must use `wss://<host>:8084/mqtt` over HTTPS Pages (no `ws://`, no mixed content).
- Remote OTA is on-demand over the authenticated MQTT session only:
  - Never host `firmware.bin` on a public/unauthenticated URL or commit it to the public Pages repo; the compiled binary contains WiFi/MQTT credentials. Do not add firmware URLs or tokens to firmware/secrets.
  - Only `oilheater-web` may publish `.../ota`; only `oilheater-device` may publish `.../ota_status` (see §5 ACL). Protect the web password like an admin credential.
  - Device enforces heater-idle gating, size/free-sketch-space checks, image/Update validation, offset/order checks, and CRC32 before `Update.end()`. CRC32 catches corruption, not malicious payloads; MQTT TLS protects transport; only the trusted web user can initiate a flash.
  - `ota` and `ota_status` are never retained; reject malformed/oversized packets; abort on timeout/disconnect; block local controls during flash.
- Do not add a public unauthenticated broker fallback in firmware or dashboard.

---

## 7. Testing and acceptance criteria

### Build/static checks
- `pio run -e d1_mini` succeeds.
- No references to `AdafruitIO`, `AdafruitIO_WiFi`, `io.feed`, `io.group`, `ifft`, `fuel->save`, `espupdate`, `jsonfeed`, `main_state`, `previousMillis_adafruit`, `period_adafruit`, `handlet_com/sun/in/thre`, `handlefuel` remain in `src/`, `include/`, `platformio.ini` (§4.14 cleanup complete).
- No hardcoded WiFi SSID/password (`WIFI_SSID`, `WIFI_PASS`, `"Espressif"`, `"Centrino2121"`) remain in `src/`/`include/`; no `WiFi.begin()` call exists outside `src/wifi_portal.cpp`.
- `git status` shows no `include/secrets.h` (gitignored); no real credentials in tracked files.
- Dashboard HTML/JS contains no credentials, no hardcoded real EMQX host, and no password persisted in `localStorage`/`sessionStorage`/cookies/URL.
- MQTT.js is vendored locally at a pinned version (or loaded from a pinned URL with SRI + `crossorigin`); no floating CDN URL, no analytics/third-party scripts.
- All MQTT payload text is rendered with `textContent`/DOM nodes; grep shows no `innerHTML`/`eval`/`document.write` use with message/state/event/log data.
    - Public Pages repo (if used) contains only `web/` static assets (`index.html`, `styles.css`, `js/`, `vendor/`) and its history/tree has no `include/config.h`, `include/secrets.h`, `.pio/`, `firmware.bin`, old `.bin` files, or credential docs.

### Functional tests
1. **Boot**: boot logs appear on USB `Serial`; after WiFi + NTP time sync, MQTT connects over TLS 8883 using CA cert (no insecure), `status=online` retained visible in MQTTX, `state` retained every ~6 s, `heartbeat` non-retained every ~5 s (and immediately on connect), `events` retained contains `System Started`/threshold. Verify `oil-heater.local` resolves on the LAN in station mode (and `http://oil-heater.local` works in AP mode), with IP fallback still present in `state`.
2. **Commands**: publish each command string to `oilheater/heater1/cmd`; verify relay/valve/display/debug behavior matches legacy mapping. Verify `FSHUT` and `reboot` require confirmation in UI; verify `ON`/`OFF`/`SOL ON`/`SOL OFF`/`UP`/`DOWN`/`Display`/`Debug`/`3`.
3. **Remote serial logs (Option 1)**:
   - Console is idle on page load; no `log` messages published until Start Log Stream.
   - Click Start -> receive the ~2 KB ring backlog in <=512-byte chunks, then live lines; compare with USB Serial: application lines match (aside from dashboard timestamps), including boot/startup lines still in the ring.
   - Chunk boundary test: verify lines split across two MQTT chunks render once, not duplicated or merged incorrectly; partial line is flushed on Stop.
   - Timestamps: each displayed line has a browser receive time; events panel shows device timestamps.
   - Stop -> device sends `OFF` and stops log publishes immediately; page close -> `OFF` best effort and device stops within 30 s keepalive timeout.
   - Disconnect MQTT/WiFi -> `logStreaming` cleared; local control continues; ring keeps latest 2 KB and backlog resumes on next start.
   - No feedback loop: log publishing does not generate new log lines continuously; publish rate stays <= 2 msg/s while streaming and zero when idle.
   - Ring overflow: generate >2 KB of prints while stream off; oldest bytes are dropped and only the last 2 KB is sent as backlog.
4. **Dashboard**: open from a phone over cellular data via Cloudflare/GitHub Pages HTTPS; connect with web credentials in Settings; switch Control ↔ Settings ↔ Admin without being asked for the password again; controls work; state/events/log render; leaving Admin stops the log stream; leaving Admin during an OTA upload prompts and aborts if confirmed; offline badge toggles if device disconnects; refresh clears the password and returns to the saved config.
5. **Offline/local safety**: disconnect WiFi/router or stop broker; local button and stage logic continue; reconnect loop restores MQTT without reboot; relay states unchanged on disconnect.
6. **LWT**: power off/reset ESP; dashboard shows `offline` retained status.
7. **Memory/stability**: monitor free heap over several minutes of connected operation and log streaming; no crash/watchdog reset; connection stable; no unbounded `String` growth in loop.
8. **Time/TLS**: verify TLS works after boot without NTP-sync failure (system time valid before first MQTT connect); if time not yet synced, MQTT retry succeeds once synced.
9. **Secrets**: wrong MQTT credentials/host are rejected; no credentials printed in logs or exposed in HTML; anonymous MQTT connection is rejected; dashboard password is not present in browser storage/URL/console after use.
10. **Remote firmware update (on-demand MQTT upload)**:
    - On page load and on idle connection, device sends no OTA traffic and does not check for/update firmware automatically.
    - Flash button disabled when heater active/disconnected; device also rejects START while `global`/stages/burner active with `ERROR heater active` and changes nothing.
    - Happy path: with heater idle, select rebuilt `.bin` in dashboard, confirm, upload -> `READY`, throttled DATA chunks, cumulative `ACK`s, progress %, CRC verified, `DONE`, device reboots, dashboard `state.fw` matches new `prog_version`, RTC event says firmware updated. Verify USB serial output on reboot.
    - On-demand repeat: build another bin with a bumped version and upload again; verify update works repeatedly and no file/host config is needed.
    - Cancel/ABORT mid-upload -> device aborts, stays on old firmware, resumes normal controls/telemetry; retry succeeds.
    - Timeout/disconnect: stop browser/network during upload -> device aborts after `OTA_TIMEOUT_MS`, old firmware stays bootable; reconnect and retry succeeds.
    - Corruption/size: modify a byte after CRC calculation or send bad CRC -> device reports `crc mismatch` and does not reboot into bad firmware; send >1 MB / >free sketch space -> `ERROR size invalid`/`begin failed`; malformed short/long DATA packets rejected safely.
    - Retransmit: simulate lost ACK (resend duplicate offset) and gap (skip offset) -> device ignores duplicate/sends current ACK; browser resends from acknowledged offset; final CRC matches.
    - During OTA: local button and MQTT commands are ignored/blocked; relay/heater/pump/valve outputs stay off; log streaming is stopped/not flushed; device publish rate stays under EMQX 10 msg/s; heap remains stable (~523 chunks for ~470 KB).
    - Rate/packet size: max DATA payload 905 bytes fits `MQTT_BUFFER_SIZE=1024`; browser throttles <=8 msg/s; upload completes in roughly 30–90 s.
    - Dashboard disables controls during upload; after `DONE` waits for online/state and shows new version; errors/timeouts are visible and allow retry.
    - No firmware URL/token added to firmware or dashboard; `.../ota` and `.../ota_status` are never retained; ACL blocks unauthorized publishing.
    - Local ArduinoOTA still works when on the same WiFi network.
11. **Security / ACL / public hosting**:
    - Open the public GitHub/Cloudflare Pages URL without logging in: page loads, but cannot connect/publish to the broker without valid web credentials; no secrets/host/firmware are exposed by the page or public repo.
    - MQTTX/attacker with no creds or wrong password is rejected; `oilheater-web` cannot publish `state/events/status/log/ota_status`; `oilheater-device` cannot publish `cmd/logcmd/ota`; all other topics denied by fallback rule.
    - Strong unique web/device passwords; web login is disabled/works only over HTTPS+WSS; verify no `ws://` fallback and no TLS warnings.
    - Inspect browser DevTools after connect: password is not in `localStorage`, `sessionStorage`, cookies, URL, DOM text, or console; network uses WSS 8084 with valid TLS.
    - Send HTML/script-like text in an event/log message (e.g. `<img src=x onerror=...>`): dashboard renders it as plain text, no script execution.
    - Confirm MQTT.js is the vendored pinned file (or SRI passes if CDN), no third-party requests are made, and GitHub/Cloudflare account has 2FA/deploy access restricted.
    - If using Cloudflare Access (optional), unauthenticated visitors are blocked before seeing the dashboard; broker auth/ACL must still reject direct MQTT connections without affected credentials.
    - Confirm existing old firmware `.bin` files are not published in the public Pages repo/history and Adafruit IO key has been revoked/rotated.
12. **WiFi provisioning and reset button (§4.13)**:
    - Fresh device (no LittleFS `/wifi.json`) boots into AP mode with SSID exactly `Oil Heater`; OLED shows setup instructions; all relays are safe/off.
    - Connect phone/PC to `Oil Heater`; portal loads at `192.168.4.1` (captive portal redirect works); enter SSID/password and Save & Restart → device reboots, connects in station mode, and proceeds with NTP/OTA/MQTT setup.
    - Saved credentials survive power cycles; router reboot/reconnect restores WiFi without re-provisioning.
    - Wrong saved password: device fails connect after timeout, stays in offline mode with local heater control working and saved file intact; no AP is started automatically.
    - 5-toggle reset: with device running (including when `ignore_but` is true / offline / in AP mode), toggle `main_switch` on/off 5 times within ~10 s → outputs go safe/off, `/wifi.json` and SDK WiFi config are cleared, device reboots into `Oil Heater` AP mode. Slower than 5 cycles in the window or a normal single toggle does not reset.
    - Reset sequence is ignored while remote OTA is active.
    - Password is never printed to USB/remote logs; no WiFi credentials exist in firmware `.bin`/`secrets.h`/config; form password field is masked.
    - LittleFS/config corruption (truncated `/wifi.json`) falls back to AP portal rather than boot-looping.
13. **Heartbeat and friendly DNS name**:
    - MQTTX/dashboard receives `oilheater/heater1/heartbeat` every ~5 s while connected (non-retained, no LWT); it starts immediately after connect and stops on disconnect/OTA. Dashboard shows last heartbeat age and marks device stale/unresponsive after ~15 s without one even if `status` is still retained `online`; reconnect resumes heartbeats and clears stale state.
    - Heartbeat does not push publish rate near EMQX 10 msg/s (state ~1/6 s + heartbeat 1/5 s).
    - Station mode: `oil-heater.local` resolves to the device IP from macOS/iOS/Android/Windows 10+ on the same LAN; `state.host` is `oil-heater.local`; dashboard shows friendly name with IP fallback. Router DHCP client list shows hostname `oil-heater` where supported.
    - AP mode: `http://oil-heater.local` opens the portal (and `http://192.168.4.1` fallback); captive DNS redirect still works. OLED/portal page show `oil-heater.local`.
    - mDNS failure does not block boot/control; IP path and MQTT continue working.
    - `oilheater-device` can publish `heartbeat` and `oilheater-web` can subscribe to it per ACL; other users cannot.

### Acceptance definition of done
All of the above pass, the physical device still behaves exactly like before for local control, WiFi credentials are provisioned via the `Oil Heater` AP portal (no hardcoded credentials) with 5-toggle reset, the device is reachable by the friendly name `oil-heater.local` with heartbeat liveness visible in the dashboard, the web dashboard can control it, show live serial output, and flash new firmware on demand from anywhere, public hosting exposes no secrets/control without broker credentials, and no Adafruit IO dependencies remain.

---

## 8. Implementation order for agents

1. Update `platformio.ini`, `.gitignore`, add `include/secrets.example.h` (MQTT only, no WiFi), create local `include/secrets.h` placeholder copy.
2. Replace `include/config.h` and remove Adafruit declarations from `include/main.h`; add OTA and WiFi provisioning constants from §4.2.
3. Add `include/wifi_portal.h` + `src/wifi_portal.cpp` per §4.13 (LittleFS `/wifi.json`, `Oil Heater` AP portal, save+restart, station connect, 5-toggle reset, `MDNS_HOSTNAME`/`oil-heater.local` in station and AP modes); remove hardcoded WiFi credentials from `src/main.cpp`/`src/OTA.cpp` when wiring it in step 6.
4. Add `include/logger.h` + `src/logger.cpp`.
5. Add `src/cloud.cpp` and delete `src/adafruit.cpp`; implement command mapping, state/events/status/heartbeat/heartbeat-timeout/log streaming, LWT, reconnect, and OTA topic routing/status publishing hooks.
6. Update `src/main.cpp`, `src/functions.cpp`, `src/OTA.cpp` (remove Adafruit, wire cloud and WiFi portal/reset loop, replace Serial with Log, add NTP system time, add OTA idle/command guards and RTC result event).
7. Add `include/ota_remote.h` + `src/ota_remote.cpp` per §4.12 (binary protocol, CRC32, `Update` writes, ACK batching, timeout/abort, RTC marker, reboot on success); wire `otaRemoteInit`/`otaRemoteLoop`/callback into `cloud.cpp` and `main.cpp`.
8. Strip dead code per §4.14 (`ifft`, Adafruit objects/handlers, unused globals/telemetry sync). Build with `pio run -e d1_mini`; fix compile errors; verify with `grep` no Adafruit/`ifft` leftovers, no dead legacy symbols, and no hardcoded WiFi credentials; check firmware size fits OTA sketch slot.
9. Create the `web/` static dashboard shell (`index.html`, `styles.css`, `js/core.js`, `js/control.js`, `js/settings.js`, `js/admin.js`, `js/app.js`) with Control/Settings/Admin routed views matching the topic/payload contract, command table, Option 1 log console behavior (idle by default, keepalive, line buffering, timestamps, cap, download), on-demand MQTT OTA uploader card (file picker, CRC32, throttled windowed chunks, ACK/retry, progress, cancel, error handling), and all §4.11/§6 security requirements (vendored pinned MQTT.js, in-memory password shared across views only, `textContent` rendering, no hardcoded host, CSP, safe public Pages deployment).
10. Run through §7 tests (especially WiFi AP provisioning + 5-toggle reset, remote serial logs Option 1, on-demand MQTT firmware update, dead-code cleanup, and security/ACL/public hosting); verify the public Pages repo contains only sanitized static assets; document any deviations or limitations in final summary.

Keep code style consistent with the existing project (2-space indentation, minimal comments, no unrelated refactors).
