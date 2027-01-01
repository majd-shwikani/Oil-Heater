#include "main.h"
#include <DNSServer.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>

static DNSServer dnsServer;
static ESP8266WebServer portalServer(80);
static bool portalActive = false;
static bool fsReady = false;

static int lastRawButton = LOW;
static int stableButton = LOW;
static unsigned long lastRawChange = 0;
static int resetCycles = 0;
static unsigned long firstCycleMs = 0;

static const char PORTAL_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Oil Heater – WiFi Setup</title>
<style>
:root{--bg:#050505;--card:#121212;--input:#2a2a2a;--primary:#3b82f6;--text:#fff;--muted:#a3a3a3;--border:rgba(255,255,255,.1);--ok:#10b981;--err:#f43f5e;}
*{margin:0;padding:0;box-sizing:border-box;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;}
body{background:var(--bg);color:var(--text);min-height:100vh;display:flex;justify-content:center;padding:40px 20px;}
.container{width:100%;max-width:500px;}
header{text-align:center;margin-bottom:32px;}
h1{font-size:1.8rem;font-weight:700;margin-bottom:6px;}
.subtitle{color:var(--muted);font-size:.9rem;}
.card{background:rgba(18,18,18,.7);border:1px solid var(--border);border-radius:24px;padding:28px;margin-bottom:20px;}
h2{font-size:1.1rem;margin-bottom:20px;}
label{display:block;margin-bottom:8px;color:var(--muted);font-size:.85rem;}
input[type=text],input[type=password]{width:100%;padding:14px 16px;background:var(--input);border:1px solid transparent;border-radius:14px;color:var(--text);font-size:1rem;outline:none;margin-bottom:18px;}
input:focus{border-color:var(--primary);}
button{width:100%;padding:15px;background:var(--primary);color:#fff;border:none;border-radius:14px;font-weight:600;font-size:1rem;cursor:pointer;}
button:disabled{opacity:.6;cursor:not-allowed;}
.row{display:flex;gap:10px;}
.row input{margin-bottom:0;}
.row button{width:auto;padding:14px 18px;background:#2a2a2a;}
.status{margin-top:18px;padding:14px;border-radius:14px;text-align:center;display:none;}
.status.success{display:block;background:rgba(16,185,129,.12);color:var(--ok);border:1px solid rgba(16,185,129,.25);}
.status.error{display:block;background:rgba(244,63,94,.12);color:var(--err);border:1px solid rgba(244,63,94,.25);}
.hint{color:var(--muted);font-size:.8rem;text-align:center;margin-top:16px;}
</style>
</head>
<body>
<div class="container">
<header>
<h1>Oil Heater</h1>
<span class="subtitle">WiFi Setup &bull; oil-heater.local</span>
</header>
<form id="wifiForm">
<div class="card">
<h2>WiFi Network</h2>
<label for="ssid">Network Name (SSID)</label>
<div class="row">
<input type="text" id="ssid" name="wifi_ssid" list="ssidList" required placeholder="Enter SSID" autocomplete="off">
<button type="button" id="scanBtn">Scan</button>
</div>
<datalist id="ssidList"></datalist>
<label for="pass" style="margin-top:18px;">Password</label>
<input type="password" id="pass" name="wifi_password" placeholder="Leave empty for open network" autocomplete="off">
</div>
<button type="submit" id="saveBtn">Save &amp; Restart</button>
<div id="status" class="status"></div>
<p class="hint">After saving, the device reboots and connects automatically.<br>Portal reachable at 192.168.4.1 and oil-heater.local</p>
</form>
</div>
<script>
var ssidInput = document.getElementById('ssid');
var passInput = document.getElementById('pass');
var scanBtn = document.getElementById('scanBtn');
var saveBtn = document.getElementById('saveBtn');
var statusBox = document.getElementById('status');
var ssidList = document.getElementById('ssidList');
scanBtn.addEventListener('click', function () {
  scanBtn.disabled = true;
  fetch('/scan').then(function (r) { return r.json(); }).then(function (nets) {
    while (ssidList.firstChild) ssidList.removeChild(ssidList.firstChild);
    for (var i = 0; i < nets.length; i++) {
      var opt = document.createElement('option');
      opt.value = nets[i].ssid;
      opt.textContent = nets[i].ssid + ' (' + nets[i].rssi + ' dBm)';
      ssidList.appendChild(opt);
    }
    scanBtn.disabled = false;
  }).catch(function () {
    scanBtn.disabled = false;
  });
});
document.getElementById('wifiForm').addEventListener('submit', function (e) {
  e.preventDefault();
  var ssid = ssidInput.value.trim();
  if (!ssid) {
    statusBox.className = 'status error';
    statusBox.textContent = 'SSID is required';
    return;
  }
  saveBtn.disabled = true;
  statusBox.className = 'status';
  statusBox.textContent = '';
  var body = 'wifi_ssid=' + encodeURIComponent(ssid) + '&wifi_password=' + encodeURIComponent(passInput.value);
  fetch('/save', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: body
  }).then(function (r) { return r.json(); }).then(function (data) {
    if (data.success) {
      statusBox.className = 'status success';
      statusBox.textContent = 'Saved. Device is restarting...';
      saveBtn.textContent = 'Saved';
    } else {
      throw new Error(data.message || 'Save failed');
    }
  }).catch(function (err) {
    statusBox.className = 'status error';
    statusBox.textContent = 'Error: ' + (err && err.message ? err.message : 'Save failed');
    saveBtn.disabled = false;
  });
});
</script>
</body>
</html>
)rawliteral";

static bool loadWifiConfig(String& ssid, String& pass) {
  if (!fsReady) return false;
  File f = LittleFS.open(WIFI_CONFIG_PATH, "r");
  if (!f) return false;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) return false;
  const char* s = doc["wifi_ssid"] | "";
  const char* p = doc["wifi_password"] | "";
  ssid = String(s);
  pass = String(p);
  ssid.trim();
  return ssid.length() > 0;
}

static bool saveWifiConfig(const String& ssid, const String& pass) {
  if (!fsReady) return false;
  const char* tmpPath = "/wifi.json.tmp";
  File f = LittleFS.open(tmpPath, "w");
  if (!f) return false;
  JsonDocument doc;
  doc["wifi_ssid"] = ssid;
  doc["wifi_password"] = pass;
  size_t written = serializeJson(doc, f);
  f.close();
  if (written == 0) {
    LittleFS.remove(tmpPath);
    return false;
  }
  LittleFS.remove(WIFI_CONFIG_PATH);
  return LittleFS.rename(tmpPath, WIFI_CONFIG_PATH);
}

static void forceSafeOutputs() {
  digitalWrite(valve_relay, LOW);
  digitalWrite(heater_relay, LOW);
  digitalWrite(pump_relay, LOW);
}

static void handlePortalRoot() {
  portalServer.sendHeader("Cache-Control", "no-store");
  portalServer.send_P(200, "text/html", PORTAL_HTML);
}

static void handlePortalScan() {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  int n = WiFi.scanNetworks();
  if (n > 0) {
    int limit = n > 20 ? 20 : n;
    for (int i = 0; i < limit; i++) {
      JsonObject item = arr.add<JsonObject>();
      item["ssid"] = WiFi.SSID(i);
      item["rssi"] = WiFi.RSSI(i);
    }
  }
  WiFi.scanDelete();
  String out;
  serializeJson(doc, out);
  portalServer.send(200, "application/json", out);
}

static void handlePortalSave() {
  if (portalServer.method() != HTTP_POST) {
    portalServer.send(404, "text/plain", "Not Found");
    return;
  }
  String ssid = portalServer.arg("wifi_ssid");
  String pass = portalServer.arg("wifi_password");
  ssid.trim();
  if (ssid.length() == 0) {
    portalServer.send(400, "application/json", "{\"success\":false,\"message\":\"SSID required\"}");
    return;
  }
  if (!saveWifiConfig(ssid, pass)) {
    portalServer.send(500, "application/json", "{\"success\":false,\"message\":\"Failed to save config\"}");
    Log.println("WiFi config save failed");
    return;
  }
  Log.println("WiFi credentials saved");
  portalServer.send(200, "application/json", "{\"success\":true}");
  delay(800);
  ESP.restart();
}

static void handlePortalNotFound() {
  if (portalServer.method() == HTTP_GET) {
    portalServer.sendHeader("Location", "http://192.168.4.1/", true);
    portalServer.send(302, "text/plain", "");
  } else {
    portalServer.send(404, "text/plain", "Not Found");
  }
}

static void startApPortal() {
  portalActive = true;
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  WiFi.softAP(AP_SSID);
  dnsServer.start(53, "*", IPAddress(192, 168, 4, 1));
  portalServer.on("/", HTTP_GET, handlePortalRoot);
  portalServer.on("/save", HTTP_POST, handlePortalSave);
  portalServer.on("/scan", HTTP_GET, handlePortalScan);
  portalServer.onNotFound(handlePortalNotFound);
  portalServer.begin();
  Log.println("WiFi setup portal started (AP: Oil Heater)");
}

void wifiPortalBegin() {
  int raw = digitalRead(main_switch);
  lastRawButton = raw;
  stableButton = raw;
  lastRawChange = millis();

  fsReady = false;
  if (!LittleFS.begin()) {
    LittleFS.format();
    fsReady = LittleFS.begin();
  } else {
    fsReady = true;
  }
  if (!fsReady) {
    Log.println("LittleFS mount failed");
  }

  String ssid, pass;
  if (!loadWifiConfig(ssid, pass)) {
    startApPortal();
    return;
  }

  Log.print("Connecting to WiFi: ");
  Log.println(ssid);
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(MDNS_HOSTNAME);
  WiFi.begin(ssid.c_str(), pass.c_str());

  unsigned long start = millis();
  unsigned long lastDot = start;
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_CONNECT_TIMEOUT_MS) {
    if (millis() - lastDot >= 500UL) {
      lastDot = millis();
      Log.print(".");
    }
    delay(10);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Log.println("");
    Log.print("WiFi Connected! IP: ");
    Log.println(WiFi.localIP());
  } else {
    Log.println("");
    Log.println("WiFi connection timed out, continuing offline");
  }
}

void wifiPortalLoop() {
  if (!portalActive) return;
  dnsServer.processNextRequest();
  portalServer.handleClient();
}

bool wifiPortalActive() {
  return portalActive;
}

bool wifiPortalConnected() {
  return WiFi.status() == WL_CONNECTED;
}

static void triggerWifiReset() {
  forceSafeOutputs();
  Log.println("WiFi credentials reset by button");
  if (fsReady) {
    LittleFS.remove(WIFI_CONFIG_PATH);
  }
  WiFi.disconnect(true, true);
  ESP.eraseConfig();
  delay(200);
  ESP.restart();
}

void wifiResetButtonLoop() {
  if (otaRemoteActive()) return;
  unsigned long now = millis();
  if (resetCycles > 0 && now - firstCycleMs > WIFI_RESET_WINDOW_MS) {
    resetCycles = 0;
  }
  int raw = digitalRead(main_switch);
  if (raw != lastRawButton) {
    lastRawButton = raw;
    lastRawChange = now;
    return;
  }
  if (now - lastRawChange < WIFI_BUTTON_DEBOUNCE_MS) return;
  if (raw == stableButton) return;

  int prev = stableButton;
  stableButton = raw;
  if (prev == HIGH && stableButton == LOW) {
    if (resetCycles == 0) firstCycleMs = now;
    resetCycles++;
    if (resetCycles >= WIFI_RESET_CYCLES) {
      if (now - firstCycleMs <= WIFI_RESET_WINDOW_MS) {
        triggerWifiReset();
      }
      resetCycles = 0;
    }
  }
}
