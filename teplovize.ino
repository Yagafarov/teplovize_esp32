#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include "AHTxx.h"

// ==================== CONFIGURATION ====================
const char* ssid        = "off";
const char* password    = "asdfghjk";
const char* WEBHOOK_URL = "https://script.google.com/macros/s/AKfycbx40IqHAvaHnkFcJixPDqsQY8jmjZ7Oj270AyD8Z9btY4zoxKvQxXvFXCcaFbqfZqum/exec";

// ── HTTP sozlamalari ───────────────────────────────────────────────────────
const int HTTP_TIMEOUT_MS = 5000;
const int MAX_RETRY       = 3;   
const int RETRY_DELAY_MS  = 1000;
const int WIFI_RETRY_MAX  = 20;  

// ── Intervallar (Manage sheet dan o'qiladi) ────────────────────────────────

unsigned long ahtIntervalMs        = 10000UL;
unsigned long lightIntervalMs      = 5000UL; 
const unsigned long SYNC_PERIOD_MS = 60000UL;

// ==================== GLOBALS ====================
WebServer        server(80);
WiFiClientSecure client;
AHTxx            aht(AHTXX_ADDRESS_X38, AHT2x_SENSOR);

unsigned long lastSendAHT      = 0;
unsigned long lastSendLight    = 0;
unsigned long lastIntervalSync = 0;

// ==================== SETUP ====================
void setup() {
  Serial.begin(115200);

  Wire.begin(21, 22);
  if (!aht.begin()) {
    Serial.println("[AHT30] ERROR: sensor topilmadi!");
  } else {
    Serial.println("[AHT30] READY");
  }

  connectWiFi();
  client.setInsecure();

  fetchIntervals();

  server.on("/",        handleRoot);
  server.on("/readAll", handleAllSensors);
  server.begin();
  Serial.println("[WEB] http://" + WiFi.localIP().toString());
}

// ==================== LOOP ====================
void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WiFi] Ulanish yo'q — qayta ulanmoqda...");
    connectWiFi();
  }

  server.handleClient();

  unsigned long now = millis();

  if (now - lastIntervalSync >= SYNC_PERIOD_MS) {
    lastIntervalSync = now;
    fetchIntervals();
  }

  if (now - lastSendAHT >= ahtIntervalMs) {
    lastSendAHT = now;
    sendAHT30Data();
  }

  if (now - lastSendLight >= lightIntervalMs) {
    lastSendLight = now;
    sendLightData();
  }
}

// ==================== WiFi ====================
void connectWiFi() {
  WiFi.begin(ssid, password);
  Serial.print("[WiFi] Ulanmoqda");
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < WIFI_RETRY_MAX) {
    delay(500);
    Serial.print(".");
    tries++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WiFi] OK — " + WiFi.localIP().toString());
  } else {
    Serial.println("\n[WiFi] XATO — keyingi loopda qayta uriniladi");
  }
}

// ==================== INTERVAL SYNC ====================
void fetchIntervals() {
  Serial.println("[INTERVAL] Sheets dan o'qilmoqda...");
  int ahtSec   = fetchManageCell("B2", (int)(ahtIntervalMs   / 1000));
  int lightSec = fetchManageCell("B3", (int)(lightIntervalMs / 1000));
  if (ahtSec   >= 1) { ahtIntervalMs   = (unsigned long)ahtSec   * 1000UL; Serial.printf("[INTERVAL] AHT:   %ds\n", ahtSec);   }
  if (lightSec >= 1) { lightIntervalMs = (unsigned long)lightSec * 1000UL; Serial.printf("[INTERVAL] LIGHT: %ds\n", lightSec); }
}

// GAS dan bitta katak qiymatini o'qiydi. Xato bo'lsa defaultVal qaytaradi.
int fetchManageCell(const char* cell, int defaultVal) {
  String url = String(WEBHOOK_URL) + "?sheet=Manage&cell=" + cell;
  HTTPClient httpC;
  httpC.begin(client, url);
  httpC.setTimeout(HTTP_TIMEOUT_MS);
  int code = httpC.GET();
  if (code != 200) {
    Serial.printf("[INTERVAL] %s: HTTP %d, default=%d\n", cell, code, defaultVal);
    httpC.end();
    return defaultVal;
  }
  String body = httpC.getString();
  httpC.end();

  DynamicJsonDocument doc(256);
  if (deserializeJson(doc, body)) return defaultVal;
  const char* status = doc["status"] | "error";
  if (strcmp(status, "ok") != 0) {
    Serial.printf("[INTERVAL] Manage sheet topilmadi, default=%d\n", defaultVal);
    return defaultVal;
  }
  int val = doc["value"] | defaultVal;
  return (val >= 1) ? val : defaultVal;
}

// ==================== SENSOR SEND ====================
// ── AHT30: temperature, humidity ──────────────────────────────────────────
void sendAHT30Data() {
  if (WiFi.status() != WL_CONNECTED) return;

  float temp = aht.readTemperature();
  float hum  = aht.readHumidity();

  if (temp == AHTXX_ERROR || hum == AHTXX_ERROR) {
    Serial.println("[AHT30] O'qish xatosi, skip");
    return;
  }

  DynamicJsonDocument doc(512);
  doc["sensor_type"] = "AHT30";    
  doc["device_id"]   = "AHT30_ESP32";
  doc["temperature"] = round(temp * 10) / 10.0;
  doc["humidity"]    = round(hum  * 10) / 10.0;
  doc["rssi"]        = WiFi.RSSI();
  doc["free_heap"]   = ESP.getFreeHeap() / 1024; 

  Serial.printf("[AHT30] %.1f°C  %.1f%%\n", temp, hum);
  sendData(doc);
}

// ── TEMT6000: light_percent, light_raw ────────────────────────────────────
void sendLightData() {
  if (WiFi.status() != WL_CONNECTED) return;

  int raw = analogRead(34);
  int pct = round((raw * 100.0) / 4095);

  DynamicJsonDocument doc(512);
  doc["sensor_type"]   = "TEMT6000";      // GAS sheet: Sensor_TEMT6000
  doc["device_id"]     = "TEMT6000_ESP32";
  doc["light_percent"] = pct;     
  doc["light_raw"]     = raw;       
  doc["rssi"]          = WiFi.RSSI();
  doc["free_heap"]     = ESP.getFreeHeap() / 1024; // KB

  Serial.printf("[TEMT6000] %d raw  %d%%\n", raw, pct);
  sendData(doc);
}

// ==================== HTTP + RETRY ====================
void sendData(DynamicJsonDocument& doc) {
  String payload;
  serializeJson(doc, payload);
  Serial.println("[HTTP] " + payload);

  for (int attempt = 1; attempt <= MAX_RETRY; attempt++) {
    Serial.printf("[HTTP] Urinish %d/%d\n", attempt, MAX_RETRY);

    HTTPClient http;
    http.begin(client, WEBHOOK_URL);
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(HTTP_TIMEOUT_MS);

    int code = http.POST(payload);

    if (code == 200 || code == 302) {
      Serial.printf("[HTTP] OK (HTTP %d)\n", code);
      http.end();
      return;
    }

    Serial.printf("[HTTP] XATO (HTTP %d)\n", code);
    http.end();

    if (attempt < MAX_RETRY) {
      delay(RETRY_DELAY_MS * attempt); // 1s → 2s → 3s progressive
    }
  }

  Serial.println("[HTTP] Barcha urinishlar muvaffaqiyatsiz");
}

// ==================== WEB SERVER ====================
void handleAllSensors() {
  float temp = aht.readTemperature();
  float hum  = aht.readHumidity();
  int   raw  = analogRead(34);

  DynamicJsonDocument doc(512);
  // Maydon nomlari Android MainActivity.kt bilan mos:
  doc["temperature"]    = (temp != AHTXX_ERROR) ? round(temp * 10) / 10.0 : 0;
  doc["humidity"]       = (hum  != AHTXX_ERROR) ? round(hum  * 10) / 10.0 : 0;
  doc["light_percent"]  = round((raw * 100.0) / 4095);
  doc["light_raw"]      = raw;
  doc["voltage"]        = round((raw * 3.3 / 4095) * 100) / 100.0;
  doc["rssi"]           = WiFi.RSSI();
  doc["free_heap"]      = ESP.getFreeHeap() / 1024; // KB
  // Hozirgi aktual intervallar (Sheets dan o'qilgan)
  doc["aht_interval"]   = (int)(ahtIntervalMs   / 1000);
  doc["light_interval"] = (int)(lightIntervalMs / 1000);

  String json;
  serializeJson(doc, json);
  server.send(200, "application/json", json);
}

void handleRoot() {
  String html = R"(
<!DOCTYPE html>
<html>
<head>
<meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'>
<title>TEPLOVIZE</title>
<style>
*{margin:0;padding:0;box-sizing:border-box}
body{font-family:'Segoe UI',sans-serif;background:#0A0A12;color:#fff;padding:30px 20px;min-height:100vh}
.title{font-family:monospace;font-size:22px;font-weight:bold;letter-spacing:.15em;margin-bottom:4px}
.subtitle{font-family:monospace;font-size:10px;color:#444466;letter-spacing:.3em;margin-bottom:28px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px;margin-bottom:14px}
.card{background:#13131F;border-radius:16px;padding:22px;border:1px solid #1A1A2E}
.card-label{font-family:monospace;font-size:10px;color:#666688;letter-spacing:.25em;margin-bottom:14px}
.val{font-family:monospace;font-weight:bold;line-height:1}
.val-big{font-size:48px}
.val-med{font-size:22px}
.unit{font-size:18px;opacity:.65;margin-left:2px}
.row{margin-bottom:10px}
.lbl{font-family:monospace;font-size:8px;color:#333350;letter-spacing:.15em}
.data{font-family:monospace;font-size:15px;font-weight:bold}
.bar-wrap{background:#1A1A2E;border-radius:4px;height:4px;margin-top:12px;overflow:hidden}
.bar{height:100%;border-radius:4px;transition:width 1s ease}
.footer{display:flex;align-items:center;gap:12px;padding-top:8px}
.line{flex:1;height:1px;background:#1A1A2E}
.ftime{font-family:monospace;font-size:8px;color:#2A2A44;letter-spacing:.1em}
.dot{width:7px;height:7px;border-radius:50%;background:#00FF99;box-shadow:0 0 6px #00FF99;animation:pulse 1.5s infinite;display:inline-block;margin-right:6px}
@keyframes pulse{0%,100%{opacity:1}50%{opacity:.3}}
</style>
</head>
<body>
<div class='title'>TEPLOVIZE</div>
<div class='subtitle'>SENSOR MONITOR — LOCAL</div>

<div class='grid'>
  <div class='card'>
    <div class='card-label'>TEMPERATURE &nbsp;<span style='font-size:9px;color:#FF4400;background:#FF440018;border:1px solid #FF440030;border-radius:4px;padding:2px 8px'>AHT30</span></div>
    <div><span class='val val-big' id='temp' style='color:#FF4400'>--.-</span><span class='unit' style='color:#FF4400'>°C</span></div>
    <div class='bar-wrap'><div class='bar' id='bar-temp' style='background:#FF4400;width:50%'></div></div>
  </div>
  <div class='card'>
    <div class='card-label'>HUMIDITY &nbsp;<span style='font-size:9px;color:#0099FF;background:#0099FF18;border:1px solid #0099FF30;border-radius:4px;padding:2px 8px'>AHT30</span></div>
    <div><span class='val val-big' id='hum' style='color:#0099FF'>--.-</span><span class='unit' style='color:#0099FF'>%RH</span></div>
    <div class='bar-wrap'><div class='bar' id='bar-hum' style='background:#0099FF;width:60%'></div></div>
  </div>
  <div class='card'>
    <div class='card-label'>ILLUMINANCE &nbsp;<span style='font-size:9px;color:#CC9900;background:#CC990018;border:1px solid #CC990030;border-radius:4px;padding:2px 8px'>TEMT6000</span></div>
    <div style='display:flex;align-items:flex-end;gap:16px'>
      <div><span class='val val-big' id='light' style='color:#FFD700'>--</span><span class='unit' style='color:#FFD700'>%</span></div>
      <div style='margin-bottom:8px'><div class='lbl'>RAW ADC</div><span class='val val-med' id='raw' style='color:#886600'>----</span></div>
    </div>
    <div class='bar-wrap'><div class='bar' id='bar-light' style='background:#FFD700;width:78%'></div></div>
  </div>
</div>

<div class='grid'>
  <div class='card'>
    <div class='card-label'>NETWORK</div>
    <div class='row'><div class='lbl'>IP ADDRESS</div><div class='data' id='ip'>--</div></div>
    <div class='row'><div class='lbl'>RSSI</div><div class='data' id='rssi'>-- dBm</div></div>
    <div class='row'><div class='lbl'>SIGNAL</div><div class='data' id='signal' style='color:#00FF99'>--</div></div>
  </div>
  <div class='card'>
    <div class='card-label'>SYSTEM</div>
    <div class='row'><div class='lbl'>FREE HEAP</div><div class='data' id='heap'>-- KB</div></div>
    <div class='row'><div class='lbl'>UPTIME</div><div class='data' id='uptime'>0s</div></div>
    <div class='row'><div class='lbl'>INTERVALS</div><div class='data' id='intervals' style='color:#666688'>T:--s  L:--s</div></div>
  </div>
</div>

<div class='footer'>
  <div class='line'></div>
  <span class='ftime'><span class='dot'></span>LAST UPDATE: <span id='time'>--:--:--</span></span>
  <div class='line'></div>
</div>

<script>
let uptime = 0;
setInterval(async () => {
  try {
    const r = await fetch('/readAll');
    const d = await r.json();

    document.getElementById('temp').innerText  = (d.temperature || 0).toFixed(1);
    document.getElementById('hum').innerText   = (d.humidity    || 0).toFixed(1);
    document.getElementById('light').innerText = d.light_percent || 0;
    document.getElementById('raw').innerText   = d.light_raw     || 0;

    const tPct = Math.round(((d.temperature + 40) / 125) * 100);
    document.getElementById('bar-temp').style.width  = Math.max(0, Math.min(100, tPct)) + '%';
    document.getElementById('bar-hum').style.width   = (d.humidity     || 0) + '%';
    document.getElementById('bar-light').style.width = (d.light_percent || 0) + '%';

    document.getElementById('ip').innerText   = window.location.hostname;
    document.getElementById('rssi').innerText = (d.rssi || 0) + ' dBm';

    const sig = d.rssi > -60 ? 'EXCELLENT' : d.rssi > -70 ? 'GOOD' : d.rssi > -80 ? 'FAIR' : 'WEAK';
    const col = d.rssi > -60 ? '#00FF99'   : d.rssi > -70 ? '#88FF44' : d.rssi > -80 ? '#FFAA00' : '#FF4444';
    document.getElementById('signal').innerText   = sig;
    document.getElementById('signal').style.color = col;

    document.getElementById('heap').innerText      = (d.free_heap || 0) + ' KB';
    document.getElementById('intervals').innerText = 'T:' + (d.aht_interval || '--') + 's  L:' + (d.light_interval || '--') + 's';

    uptime++;
    document.getElementById('uptime').innerText = uptime + 's';
    document.getElementById('time').innerText   = new Date().toLocaleTimeString();
  } catch(e) {
    console.error('fetch error:', e);
  }
}, 2000);
</script>
</body>
</html>)";

  server.send(200, "text/html", html);
}
