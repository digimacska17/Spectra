// =============================================================================
//  WebServer.cpp — Async HTTP REST server + Server-Sent Events (SSE)
//
//  The web UI (index.html) is stored in LittleFS and served on GET /.
//  Live sensor data is streamed to the browser over a persistent SSE
//  connection at GET /api/events. All other routes are REST endpoints.
//
//  REST API:
//    GET  /                          Serve index.html from LittleFS
//    GET  /api/events                SSE stream: status / sample / config events
//    GET  /api/wifi/status           Current WiFi mode, IP, SSID, RSSI, MAC
//    POST /api/wifi/config           Save and apply AP or STA configuration
//    GET  /api/wifi/scan             Scan nearby WiFi networks
//    POST /api/wifi/reset            Factory-reset WiFi settings and reboot
//    GET  /api/config                Active sensor configuration
//    POST /api/config                Apply and save new sensor configuration
//    POST /api/command               Sensor command: START | STOP | GET_STATUS | GET_CONFIG
//    GET  /api/captures              List all saved spectral captures
//    GET  /api/captures/export.csv   Download all captures as a CSV file
//    GET  /api/captures/:id          Single capture record as JSON
//    POST /api/captures              Save the current sample as a named capture
//    POST /api/captures/delete       Delete captures by ID array
//    GET  /api/calibration/factors   Current per-channel scale factors
//    POST /api/calibration/factors   Save per-channel scale factors to NVS
//    POST /api/calibration/capture   Capture dark or white reference from live sample
//    POST /api/calibration/reset     Clear all calibration data
// =============================================================================

#include "WebServer.h"
#include "WiFiManager.h"

#include <Arduino.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>

#include "../TCS3448Manager/TCS3448Manager.h"
#include "../nvs_manager/nvs_manager.h"

// =============================================================================
//  Calibration — NVS storage
// =============================================================================

#define CAL_NVS_NS "spectra_cal"  // NVS namespace for calibration data

// Canonical channel names in calibration order (matches CIE CMF table in UI).
static const char* CAL_CHANNELS[] = {
  "F1","F2","FZ","F3","F4","F5","FY","FXL","F6","F7","F8","NIR"
};
static const uint8_t CAL_CH_COUNT = 12;

// All calibration state held in RAM; persisted to NVS on every change.
struct CalibrationData {
  float    factors[12] = { 1,1,1,1,1,1,1,1,1,1,1,1 };  // Per-channel multipliers
  bool     hasDark     = false;    // True once a dark reference has been captured
  bool     hasWhite    = false;    // True once a white reference has been captured
  uint16_t dark[12]    = {};       // Raw ADC counts captured in darkness
  uint16_t white[12]   = {};       // Dark-corrected counts captured on white reference
};
static CalibrationData _cal;

// Save all calibration fields to NVS as raw byte arrays.
static void calSaveNVS() {
  Preferences p;
  if (!p.begin(CAL_NVS_NS, false)) { Serial.println("[Cal] NVS open failed"); return; }
  p.putBytes("factors", _cal.factors, sizeof(_cal.factors));
  p.putBytes("dark",    _cal.dark,    sizeof(_cal.dark));
  p.putBytes("white",   _cal.white,   sizeof(_cal.white));
  p.putBool ("hasDark",  _cal.hasDark);
  p.putBool ("hasWhite", _cal.hasWhite);
  p.end();
  Serial.println("[Cal] saved to NVS");
}

// Restore calibration from NVS at startup. Silently skips missing keys.
static void calLoadNVS() {
  Preferences p;
  if (!p.begin(CAL_NVS_NS, true)) return;  // Read-only open
  if (p.getBytesLength("factors") == sizeof(_cal.factors))
    p.getBytes("factors", _cal.factors, sizeof(_cal.factors));
  if (p.getBytesLength("dark") == sizeof(_cal.dark)) {
    p.getBytes("dark", _cal.dark, sizeof(_cal.dark));
    _cal.hasDark = p.getBool("hasDark", false);
  }
  if (p.getBytesLength("white") == sizeof(_cal.white)) {
    p.getBytes("white", _cal.white, sizeof(_cal.white));
    _cal.hasWhite = p.getBool("hasWhite", false);
  }
  p.end();
  Serial.printf("[Cal] loaded from NVS — dark=%d white=%d factors[0]=%.3f\n",
                _cal.hasDark, _cal.hasWhite, _cal.factors[0]);
}

// =============================================================================
//  Module-level state
// =============================================================================

// Most recent spectral sample, cached so capture can be saved any time.
static TCS3448Sample _lastSample;
static bool          _hasSample = false;

// In-memory capture store (RAM only — lost on reboot, exported to CSV for persistence).
struct CaptureRecord {
  uint16_t id              = 0;
  char     description[81] = "";
  uint32_t uptimeMs        = 0;
  uint8_t  gainCode        = 0;
  double   integrationMs   = 0;
  uint16_t ledCurrentMa    = 0;
  uint16_t channels[18]    = {};
  uint8_t  channelCount    = 0;
  uint16_t adcFullScale    = 0;
};
static const uint8_t  MAX_CAPTURES   = 100;
static CaptureRecord  _captures[MAX_CAPTURES];
static uint8_t        _captureCount  = 0;
static uint16_t       _captureNextId = 1;

// Async web server instance and SSE event source.
static AsyncWebServer   _server(80);
static AsyncEventSource _sse("/api/events");

// SMUX output channel names in acquisition order.
// This order is fixed by the AS7343 hardware and matches what TCS3448Manager delivers.
static const char* CH_NAMES[18] = {
  "FZ","FY","FXL","NIR","VIS_TL_0","VIS_BR_0",
  "F2","F3","F4","F6","VIS_TL_1","VIS_BR_1",
  "F1","F7","F8","F5","VIS_TL_2","VIS_BR_2"
};

// Gain multiplier lookup indexed by gain code (0–12).
static const uint8_t GAIN_CODES   = 13;
static const double  GAINS[13]    = { 0.5,1,2,4,8,16,32,64,128,256,512,1024,2048 };

// =============================================================================
//  JSON serialisation helpers
// =============================================================================

// Serialise a sensor config struct to a JSON string.
static String configJson(const TCS3448Config& cfg, bool valid, uint16_t adcFullScale) {
  JsonDocument doc;
  const uint8_t gc = static_cast<uint8_t>(cfg.gain);
  doc["gainCode"]      = gc;
  doc["gain"]          = (gc < GAIN_CODES) ? GAINS[gc] : 0;
  doc["integrationMs"] = cfg.integrationMs;
  doc["ledCurrentMa"]  = cfg.ledCurrent;
  doc["ledEnabled"]    = cfg.ledEnabled;
  doc["ledAuto"]       = cfg.ledAuto;
  doc["smux"]          = static_cast<uint8_t>(cfg.smux);
  doc["autozero"]      = static_cast<uint8_t>(cfg.autozero);
  doc["intervalMs"]    = cfg.sampleIntervalMs;
  doc["adcFullScale"]  = adcFullScale;
  doc["valid"]         = valid;
  String out; serializeJson(doc, out); return out;
}

// Serialise a sensor status struct to a JSON string.
static String statusJson(const TCS3448Status& s) {
  JsonDocument doc;
  doc["ready"]       = s.ready;
  doc["acquiring"]   = s.acquiring;
  doc["error"]       = static_cast<uint8_t>(s.error);
  doc["sampleCount"] = s.sampleCount;
  doc["uptimeMs"]    = millis();
  doc["intervalMs"]  = 0;
  String out; serializeJson(doc, out); return out;
}

// =============================================================================
//  HTTP response helpers
// =============================================================================

// Add permissive CORS headers so the UI works when served from a different origin.
static void addCors(AsyncWebServerResponse* resp) {
  resp->addHeader("Access-Control-Allow-Origin",  "*");
  resp->addHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  resp->addHeader("Access-Control-Allow-Headers", "Content-Type");
}

static void sendJson(AsyncWebServerRequest* req, const String& body, int code = 200) {
  auto* resp = req->beginResponse(code, "application/json", body);
  addCors(resp);
  req->send(resp);
}

static void sendOk(AsyncWebServerRequest* req) {
  sendJson(req, "{\"ok\":true}");
}

static void sendError(AsyncWebServerRequest* req, const char* msg, int code = 400) {
  JsonDocument doc;
  doc["ok"]    = false;
  doc["error"] = msg;
  String s; serializeJson(doc, s);
  sendJson(req, s, code);
}

// =============================================================================
//  SSE push functions — called from main loop whenever new data is available
// =============================================================================

void SpectralWebServer::PushSample(const TCS3448Sample& s) {
  _lastSample = s;
  _hasSample  = true;
  if (!_sse.count()) return;  // No clients connected — skip serialisation

  // Calibration channel order. Must match the CAL_CHANNELS array.
  const char* calOrder[CAL_CH_COUNT] = {
    "F1","F2","FZ","F3","F4","F5","FY","FXL","F6","F7","F8","NIR"
  };

  JsonDocument doc;
  const uint8_t gc = static_cast<uint8_t>(s.gain);
  doc["sequence"]     = s.sequence;
  doc["timestampMs"]  = s.timestampMs;
  doc["gainCode"]     = gc;
  doc["gain"]         = (gc < GAIN_CODES) ? GAINS[gc] : 0;
  doc["saturated"]    = s.saturated;
  doc["channelCount"] = s.channelCount;
  doc["adcFullScale"] = TCS3448Manager::GetADCFullScale();
  doc["flickerHz"]    = TCS3448Manager::GetFlickerHz();
  doc["calDark"]      = _cal.hasDark;
  doc["calWhite"]     = _cal.hasWhite;

  auto ch = doc["channels"].to<JsonArray>();

  for (uint8_t i = 0; i < s.channelCount && i < 18; ++i) {
    // Find this channel's index in the calibration arrays.
    uint8_t calIdx = 0xFF;
    for (uint8_t ci = 0; ci < CAL_CH_COUNT; ++ci) {
      if (strcmp(CH_NAMES[i], calOrder[ci]) == 0) { calIdx = ci; break; }
    }

    float value = static_cast<float>(s.channels[i]);

    // Step 1: Subtract the dark reference to remove sensor noise floor.
    if (_cal.hasDark && calIdx < CAL_CH_COUNT) {
      value -= static_cast<float>(_cal.dark[calIdx]);
      if (value < 0) value = 0;
    }

    // Step 2: Normalise against the white reference so all channels read
    //         equally under the reference illuminant. white[] is already
    //         dark-corrected at capture time, so it represents net signal.
    if (_cal.hasWhite && calIdx < CAL_CH_COUNT && _cal.white[calIdx] > 0) {
      value /= static_cast<float>(_cal.white[calIdx]);
      // Scale back to raw ADC units using the mean white level as the anchor,
      // so the chart Y-axis remains in counts rather than normalised 0–1.
      uint32_t sum = 0; uint8_t cnt = 0;
      for (uint8_t ci = 0; ci < CAL_CH_COUNT; ++ci)
        if (_cal.white[ci] > 0) { sum += _cal.white[ci]; cnt++; }
      if (cnt > 0) value *= static_cast<float>(sum) / cnt;
    }

    // Step 3: Apply the user-defined per-channel scale factor.
    if (calIdx < CAL_CH_COUNT) value *= _cal.factors[calIdx];

    auto pair = ch.add<JsonArray>();
    pair.add(CH_NAMES[i]);
    pair.add(static_cast<uint16_t>(value));
  }

  String out; serializeJson(doc, out);
  _sse.send(out.c_str(), "sample");
}

void SpectralWebServer::PushStatus(const TCS3448Status& s) {
  if (!_sse.count()) return;
  _sse.send(statusJson(s).c_str(), "status");
}

void SpectralWebServer::PushConfig(const TCS3448Config& cfg, bool valid, uint16_t adcFullScale) {
  if (!_sse.count()) return;
  _sse.send(configJson(cfg, valid, adcFullScale).c_str(), "config");
}

// =============================================================================
//  Init — register all HTTP routes and start the server
// =============================================================================

void SpectralWebServer::Init() {
  calLoadNVS();  // Restore persisted calibration before handling any requests

  // Mount the LittleFS partition where index.html is stored.
  if (!LittleFS.begin(true)) {
    Serial.println("[WebServer] LittleFS mount FAILED — run: pio run --target uploadfs");
  } else {
    Serial.println("[WebServer] LittleFS mounted OK");
    File root = LittleFS.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile())
      Serial.printf("[WebServer] LittleFS: %s (%u bytes)\n", f.name(), f.size());
  }

  // ── Serve index.html explicitly for the root path.
  // Using serveStatic alone is unreliable across ESPAsyncWebServer versions.
  _server.on("/", HTTP_GET, [](AsyncWebServerRequest* req) {
    if (LittleFS.exists("/index.html")) {
      req->send(LittleFS, "/index.html", "text/html");
    } else {
      // Fallback page shown when uploadfs has not been run.
      req->send(200, "text/html",
        "<!doctype html><html><head><meta charset='utf-8'><title>Spectra</title></head>"
        "<body style='background:#07111c;color:#e4eef5;font-family:sans-serif;"
        "display:flex;align-items:center;justify-content:center;height:100vh;margin:0'>"
        "<div style='text-align:center'><h1>SPECTRA</h1>"
        "<p style='color:#5b7a8c'>TCS3448 &middot; ESP32</p>"
        "<p style='color:#f87171'>Web UI not found.<br>"
        "Run: <code>pio run --target uploadfs</code></p></div></body></html>");
    }
  });

  // Serve any other static files (icons, etc.) directly from LittleFS.
  _server.serveStatic("/", LittleFS, "/");

  // Handle CORS preflight requests and return a helpful 404 for unknown paths.
  _server.onNotFound([](AsyncWebServerRequest* req) {
    if (req->method() == HTTP_OPTIONS) {
      auto* resp = req->beginResponse(204); addCors(resp); req->send(resp);
    } else {
      req->send(404, "text/plain",
        "Spectra — not found: " + req->url() + "\nTry http://192.168.4.1/");
    }
  });

  // ── SSE endpoint: push initial state to each newly connected client.
  _sse.onConnect([](AsyncEventSourceClient* cli) {
    const auto s   = TCS3448Manager::GetStatus();
    const auto cfg = TCS3448Manager::GetConfig();
    cli->send(statusJson(s).c_str(), "status");
    cli->send(configJson(cfg, s.ready, TCS3448Manager::GetADCFullScale()).c_str(), "config");
    Serial.printf("[SSE] client connected — total: %u\n", _sse.count());
  });
  _server.addHandler(&_sse);

  // ── WiFi status ───────────────────────────────────────────────────
  _server.on("/api/wifi/status", HTTP_GET, [](AsyncWebServerRequest* req) {
    const auto& cfg = WiFiManager::GetConfig();
    JsonDocument doc;
    doc["mode"]       = WiFiManager::GetMode();
    doc["ip"]         = WiFiManager::GetIP();
    doc["ssid"]       = (cfg.mode == SpectraWiFiMode::STA) ? cfg.staSsid : cfg.apSsid;
    doc["ap_ssid"]    = cfg.apSsid;
    doc["ap_channel"] = cfg.apChannel;
    doc["sta_ssid"]   = cfg.staSsid;
    doc["hostname"]   = cfg.hostname;
    doc["rssi"]       = WiFiManager::GetRSSI();
    doc["mac"]        = WiFiManager::GetMac();
    String body; serializeJson(doc, body);
    sendJson(req, body);
  });

  // ── WiFi config: save and restart ────────────────────────────────
  _server.on("/api/wifi/config", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      if (deserializeJson(doc, data, len)) { sendError(req, "bad json"); return; }
      WiFiNetConfig cfg;
      WiFiManager::LoadConfig(cfg);
      const char* mode = doc["mode"] | "ap";
      if (strcmp(mode, "sta") == 0) {
        cfg.mode = SpectraWiFiMode::STA;
        strlcpy(cfg.staSsid,    doc["ssid"]     | "",                    sizeof(cfg.staSsid));
        strlcpy(cfg.staPass,    doc["pass"]     | "",                    sizeof(cfg.staPass));
        strlcpy(cfg.hostname,   doc["hostname"] | WIFI_DEFAULT_HOSTNAME, sizeof(cfg.hostname));
        cfg.staFallback = doc["fallback"] | true;
        cfg.otaEnabled  = doc["ota"]      | false;
        cfg.mdnsEnabled = doc["mdns"]     | true;
        cfg.staStaticIP = doc["staticIP"] | false;
        if (cfg.staStaticIP) {
          strlcpy(cfg.staIP,      doc["ip"]      | "", sizeof(cfg.staIP));
          strlcpy(cfg.staGateway, doc["gateway"] | "", sizeof(cfg.staGateway));
          strlcpy(cfg.staMask,    doc["mask"]    | "", sizeof(cfg.staMask));
          strlcpy(cfg.staDns,     doc["dns"]     | "", sizeof(cfg.staDns));
        }
      } else {
        cfg.mode = SpectraWiFiMode::AP;
        strlcpy(cfg.apSsid, doc["ssid"] | WIFI_DEFAULT_AP_SSID, sizeof(cfg.apSsid));
        strlcpy(cfg.apPass, doc["pass"] | "",                   sizeof(cfg.apPass));
        cfg.apChannel = doc["channel"] | WIFI_DEFAULT_AP_CHANNEL;
        cfg.apMaxConn = doc["maxConn"] | WIFI_DEFAULT_AP_MAXCONN;
        cfg.apHidden  = doc["hidden"]  | false;
      }
      WiFiManager::SaveConfig(cfg);
      sendOk(req);
      delay(300);       // Let the HTTP response finish before restarting
      ESP.restart();
    }
  );

  // ── WiFi network scan ─────────────────────────────────────────────
  _server.on("/api/wifi/scan", HTTP_GET, [](AsyncWebServerRequest* req) {
    int n = WiFi.scanNetworks(false, true);
    JsonDocument doc;
    auto arr = doc.to<JsonArray>();
    for (int i = 0; i < n && i < 20; ++i) {
      auto net = arr.add<JsonObject>();
      net["ssid"]    = WiFi.SSID(i);
      net["rssi"]    = WiFi.RSSI(i);
      net["channel"] = WiFi.channel(i);
      net["secure"]  = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    }
    WiFi.scanDelete();
    String body; serializeJson(doc, body);
    sendJson(req, body);
  });

  // ── WiFi factory reset ────────────────────────────────────────────
  _server.on("/api/wifi/reset", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      WiFiManager::ResetConfig(); sendOk(req); delay(300); ESP.restart();
    },
    nullptr, nullptr
  );

  // ── Sensor configuration GET ──────────────────────────────────────
  _server.on("/api/config", HTTP_GET, [](AsyncWebServerRequest* req) {
    const auto cfg = TCS3448Manager::GetConfig();
    const auto s   = TCS3448Manager::GetStatus();
    sendJson(req, configJson(cfg, s.ready, TCS3448Manager::GetADCFullScale()));
  });

  // ── Sensor configuration POST ─────────────────────────────────────
  // Accepts a partial JSON object; only fields present are updated.
  _server.on("/api/config", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      if (deserializeJson(doc, data, len)) { sendError(req, "bad json"); return; }
      TCS3448Config cfg = TCS3448Manager::GetConfig();
      // Apply only the fields that were actually sent in the request.
      if (!doc["gainCode"].isNull())      cfg.gain             = static_cast<TCS3448Gain>(doc["gainCode"].as<uint8_t>());
      if (!doc["integrationMs"].isNull()) cfg.integrationMs    = doc["integrationMs"].as<double>();
      if (!doc["ledCurrentMa"].isNull())  cfg.ledCurrent       = doc["ledCurrentMa"].as<uint16_t>();
      if (!doc["ledEnabled"].isNull())    cfg.ledEnabled       = doc["ledEnabled"].as<bool>();
      if (!doc["ledAuto"].isNull())       cfg.ledAuto          = doc["ledAuto"].as<bool>();
      if (!doc["smux"].isNull())          cfg.smux             = static_cast<TCS3448SmuxMode>(doc["smux"].as<uint8_t>());
      if (!doc["autozero"].isNull())      cfg.autozero         = static_cast<TCS3448AutoZeroMode>(doc["autozero"].as<uint8_t>());
      if (!doc["intervalMs"].isNull())    cfg.sampleIntervalMs = doc["intervalMs"].as<uint32_t>();
      const auto result = TCS3448Manager::ApplyConfig(cfg);
      if (result != TCS3448Error::None) {
        sendError(req, "config apply failed");
      } else {
        NVSManager::Save(cfg);
        sendOk(req);
        SpectralWebServer::PushConfig(cfg, TCS3448Manager::GetStatus().ready,
                                      TCS3448Manager::GetADCFullScale());
      }
    }
  );

  // ── Sensor command ────────────────────────────────────────────────
  _server.on("/api/command", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      if (deserializeJson(doc, data, len)) { sendError(req, "bad json"); return; }
      const char* cmd = doc["cmd"] | "";
      if      (strcmp(cmd, "START") == 0)      { TCS3448Manager::StartAcquisition(); sendOk(req); }
      else if (strcmp(cmd, "STOP")  == 0)      { TCS3448Manager::StopAcquisition();  sendOk(req); }
      else if (strcmp(cmd, "GET_STATUS") == 0) { sendOk(req); }
      else if (strcmp(cmd, "GET_CONFIG") == 0) { sendOk(req); }
      else                                     { sendError(req, "unknown command"); return; }
      SpectralWebServer::PushStatus(TCS3448Manager::GetStatus());
    }
  );

  // ── Captures list ─────────────────────────────────────────────────
  _server.on("/api/captures", HTTP_GET, [](AsyncWebServerRequest* req) {
    JsonDocument doc;
    auto arr = doc.to<JsonArray>();
    for (uint8_t i = 0; i < _captureCount; ++i) {
      const auto& r = _captures[i];
      auto obj = arr.add<JsonObject>();
      obj["id"]            = r.id;
      obj["description"]   = r.description;
      obj["uptimeMs"]      = r.uptimeMs;
      obj["gainCode"]      = r.gainCode;
      obj["integrationMs"] = r.integrationMs;
      obj["ledCurrentMa"]  = r.ledCurrentMa;
      obj["adcFullScale"]  = r.adcFullScale;
    }
    String body; serializeJson(doc, body);
    sendJson(req, body);
  });

  // ── CSV export — registered before the wildcard GET to take priority.
  _server.on("/api/captures/export.csv", HTTP_GET, [](AsyncWebServerRequest* req) {
    String csv = "id,description,uptimeMs,gainCode,integrationMs,ledCurrentMa";
    for (uint8_t j = 0; j < 18; ++j) csv += String(",") + CH_NAMES[j];
    csv += "\n";
    for (uint8_t i = 0; i < _captureCount; ++i) {
      const auto& r = _captures[i];
      csv += String(r.id) + ",\"" + r.description + "\"," +
             r.uptimeMs + "," + r.gainCode + "," + r.integrationMs + "," + r.ledCurrentMa;
      for (uint8_t j = 0; j < 18; ++j)
        csv += String(",") + (j < r.channelCount ? r.channels[j] : 0);
      csv += "\n";
    }
    auto* resp = req->beginResponse(200, "text/csv", csv);
    resp->addHeader("Content-Disposition", "attachment; filename=\"spectra_captures.csv\"");
    addCors(resp);
    req->send(resp);
  });

  // ── Single capture by ID — wildcard matches /api/captures/42 etc.
  _server.on("/api/captures/*", HTTP_GET, [](AsyncWebServerRequest* req) {
    const int id = req->url().substring(req->url().lastIndexOf('/') + 1).toInt();
    for (uint8_t i = 0; i < _captureCount; ++i) {
      if (_captures[i].id != id) continue;
      const auto& r = _captures[i];
      JsonDocument doc;
      doc["id"]            = r.id;
      doc["description"]   = r.description;
      doc["uptimeMs"]      = r.uptimeMs;
      doc["gainCode"]      = r.gainCode;
      doc["integrationMs"] = r.integrationMs;
      doc["ledCurrentMa"]  = r.ledCurrentMa;
      doc["adcFullScale"]  = r.adcFullScale;
      doc["channelCount"]  = r.channelCount;
      auto ch = doc["channels"].to<JsonArray>();
      for (uint8_t j = 0; j < r.channelCount && j < 18; ++j) {
        auto pair = ch.add<JsonArray>();
        pair.add(CH_NAMES[j]);
        pair.add(r.channels[j]);
      }
      String body; serializeJson(doc, body);
      sendJson(req, body);
      return;
    }
    sendError(req, "not found", 404);
  });

  // ── Save current sample as a named capture ────────────────────────
  _server.on("/api/captures", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      if (_captureCount >= MAX_CAPTURES) { sendError(req, "storage full"); return; }
      if (!_hasSample)                   { sendError(req, "no sample available"); return; }
      JsonDocument doc;
      deserializeJson(doc, data, len);  // Description is optional — ignore parse error
      const auto cfg = TCS3448Manager::GetConfig();
      auto& r = _captures[_captureCount++];
      r.id            = _captureNextId++;
      r.uptimeMs      = millis();
      r.gainCode      = static_cast<uint8_t>(cfg.gain);
      r.integrationMs = cfg.integrationMs;
      r.ledCurrentMa  = cfg.ledCurrent;
      r.adcFullScale  = TCS3448Manager::GetADCFullScale();
      r.channelCount  = _lastSample.channelCount;
      memcpy(r.channels, _lastSample.channels, sizeof(uint16_t) * _lastSample.channelCount);
      strlcpy(r.description, doc["description"] | "", sizeof(r.description));
      JsonDocument resp;
      resp["ok"] = true;
      resp["id"] = r.id;
      String body; serializeJson(resp, body);
      sendJson(req, body);
    }
  );

  // ── Delete captures by ID ─────────────────────────────────────────
  _server.on("/api/captures/delete", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      if (deserializeJson(doc, data, len)) { sendError(req, "bad json"); return; }
      uint8_t removed = 0;
      for (JsonVariant idVal : doc["ids"].as<JsonArray>()) {
        const uint16_t id = idVal.as<uint16_t>();
        for (uint8_t i = 0; i < _captureCount; ++i) {
          if (_captures[i].id != id) continue;
          memmove(&_captures[i], &_captures[i + 1],
                  sizeof(CaptureRecord) * (_captureCount - i - 1));
          --_captureCount; ++removed; break;
        }
      }
      JsonDocument resp;
      resp["ok"]      = true;
      resp["removed"] = removed;
      String body; serializeJson(resp, body);
      sendJson(req, body);
    }
  );

  // ── Calibration: GET current scale factors ────────────────────────
  _server.on("/api/calibration/factors", HTTP_GET, [](AsyncWebServerRequest* req) {
    JsonDocument doc;
    for (uint8_t i = 0; i < CAL_CH_COUNT; ++i) doc[CAL_CHANNELS[i]] = _cal.factors[i];
    doc["hasDark"]  = _cal.hasDark;
    doc["hasWhite"] = _cal.hasWhite;
    String body; serializeJson(doc, body);
    sendJson(req, body);
  });

  // ── Calibration: POST new scale factors ───────────────────────────
  // Accepts a JSON object with any subset of channel keys, e.g.:
  //   { "F1": 0.95, "F6": 1.10, "NIR": 0.80 }
  // Unknown keys are silently ignored.
  _server.on("/api/calibration/factors", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, data, len);
      if (err) {
        Serial.printf("[Cal] POST parse error: %s  raw=%.*s\n",
                      err.c_str(), (int)min(len, (size_t)80), (char*)data);
        sendError(req, "bad json"); return;
      }
      uint8_t updated = 0;
      // Iterate the received object and match keys to known channel names.
      for (JsonPair kv : doc.as<JsonObject>()) {
        for (uint8_t i = 0; i < CAL_CH_COUNT; ++i) {
          if (strcmp(kv.key().c_str(), CAL_CHANNELS[i]) == 0) {
            _cal.factors[i] = constrain(kv.value().as<float>(), 0.001f, 100.0f);
            updated++;
            break;
          }
        }
      }
      Serial.printf("[Cal] POST updated %u/%u channels\n", updated, CAL_CH_COUNT);
      for (uint8_t i = 0; i < CAL_CH_COUNT; ++i)
        Serial.printf("  %s = %.4f\n", CAL_CHANNELS[i], _cal.factors[i]);
      if (updated == 0) { sendError(req, "no matching channel keys"); return; }
      calSaveNVS();
      // Echo back the confirmed stored values so the browser can verify.
      JsonDocument resp;
      resp["ok"]      = true;
      resp["updated"] = updated;
      for (uint8_t i = 0; i < CAL_CH_COUNT; ++i) resp[CAL_CHANNELS[i]] = _cal.factors[i];
      String body; serializeJson(resp, body);
      sendJson(req, body);
    }
  );

  // ── Calibration: capture dark or white reference ──────────────────
  // Requires an active measurement (START must have been pressed).
  _server.on("/api/calibration/capture", HTTP_POST,
    [](AsyncWebServerRequest*) {},
    nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t, size_t) {
      JsonDocument doc;
      if (deserializeJson(doc, data, len)) { sendError(req, "bad json"); return; }
      const char* type = doc["type"] | "dark";
      if (!_hasSample) { sendError(req, "no sample available"); return; }

      const bool isDark = strcmp(type, "dark") == 0;
      uint16_t* buf = isDark ? _cal.dark : _cal.white;
      const char* calOrder[] = { "F1","F2","FZ","F3","F4","F5","FY","FXL","F6","F7","F8","NIR" };

      // Map each calibration channel to its SMUX position and read its count.
      for (uint8_t ci = 0; ci < CAL_CH_COUNT; ++ci) {
        buf[ci] = 0;
        for (uint8_t si = 0; si < _lastSample.channelCount && si < 18; ++si) {
          if (strcmp(CH_NAMES[si], calOrder[ci]) == 0) { buf[ci] = _lastSample.channels[si]; break; }
        }
      }

      if (isDark) {
        _cal.hasDark = true;
      } else {
        _cal.hasWhite = true;
        // Subtract the dark reference from the white capture immediately
        // so white[] already holds the net signal (no dark offset included).
        if (_cal.hasDark) {
          for (uint8_t ci = 0; ci < CAL_CH_COUNT; ++ci) {
            uint16_t d = _cal.dark[ci];
            buf[ci] = (buf[ci] > d) ? (buf[ci] - d) : 0;
          }
        }
      }

      calSaveNVS();  // Persist so references survive reboot

      JsonDocument resp;
      resp["ok"]   = true;
      resp["type"] = type;
      auto vals = resp["values"].to<JsonObject>();
      for (uint8_t i = 0; i < CAL_CH_COUNT; ++i) vals[calOrder[i]] = buf[i];
      String body; serializeJson(resp, body);
      sendJson(req, body);
      Serial.printf("[Cal] %s reference captured\n", type);
    }
  );

  // ── Calibration: reset all data ───────────────────────────────────
  _server.on("/api/calibration/reset", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      _cal = CalibrationData{};
      calSaveNVS();
      sendOk(req);
      Serial.println("[Cal] all calibration data cleared");
    },
    nullptr, nullptr
  );

  _server.begin();
  Serial.printf("[WebServer] Listening on http://%s\n", WiFiManager::GetIP().c_str());
}

// =============================================================================
//  Update — called every loop()
// =============================================================================

void SpectralWebServer::Update() {
  // Send a heartbeat comment every 25 seconds to prevent SSE connection timeouts.
  static unsigned long _lastHb = 0;
  if (millis() - _lastHb > 25000) {
    _lastHb = millis();
    if (_sse.count()) _sse.send("", "heartbeat");
  }
}
