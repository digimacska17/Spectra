// =============================================================================
//  WiFiManager.cpp — WiFi lifecycle management
//
//  Supports two operating modes:
//    AP  (Access Point)  — ESP32 creates a hotspot; default IP 192.168.4.1
//    STA (Station)       — ESP32 joins an existing network via DHCP or static IP
//
//  Configuration is persisted in NVS so it survives power cycles.
//  If STA mode fails to connect within WIFI_STA_TIMEOUT_MS and staFallback
//  is true, the device automatically falls back to AP mode.
// =============================================================================

#include "WiFiManager.h"

#include <WiFi.h>
#include <Preferences.h>
#include <ESPmDNS.h>

// ── Module state ──────────────────────────────────────────────────
static WiFiNetConfig  _cfg;
static bool           _connected   = false;
static unsigned long  _staStartMs  = 0;

// =============================================================================
//  NVS persistence
// =============================================================================

bool WiFiManager::LoadConfig(WiFiNetConfig& cfg) {
  Preferences prefs;
  if (!prefs.begin(WIFI_NVS_NAMESPACE, true)) return false;  // Open read-only

  cfg.mode      = static_cast<SpectraWiFiMode>(prefs.getUChar("mode", 0));
  prefs.getString("apSsid",   cfg.apSsid,    sizeof(cfg.apSsid));
  prefs.getString("apPass",   cfg.apPass,    sizeof(cfg.apPass));
  cfg.apChannel = prefs.getUChar("apCh",   WIFI_DEFAULT_AP_CHANNEL);
  cfg.apMaxConn = prefs.getUChar("apMax",  WIFI_DEFAULT_AP_MAXCONN);
  cfg.apHidden  = prefs.getBool ("apHid",  false);
  prefs.getString("staSsid",  cfg.staSsid,   sizeof(cfg.staSsid));
  prefs.getString("staPass",  cfg.staPass,   sizeof(cfg.staPass));
  prefs.getString("hostname", cfg.hostname,  sizeof(cfg.hostname));
  cfg.staFallback = prefs.getBool("staFallback", true);
  cfg.otaEnabled  = prefs.getBool("ota",   false);
  cfg.mdnsEnabled = prefs.getBool("mdns",  true);
  cfg.staStaticIP = prefs.getBool("staticIP", false);
  prefs.getString("staIP",    cfg.staIP,      sizeof(cfg.staIP));
  prefs.getString("staGW",    cfg.staGateway, sizeof(cfg.staGateway));
  prefs.getString("staMask",  cfg.staMask,    sizeof(cfg.staMask));
  prefs.getString("staDNS",   cfg.staDns,     sizeof(cfg.staDns));
  prefs.end();
  return true;
}

bool WiFiManager::SaveConfig(const WiFiNetConfig& cfg) {
  Preferences prefs;
  if (!prefs.begin(WIFI_NVS_NAMESPACE, false)) return false;  // Open read-write

  prefs.putUChar ("mode",        static_cast<uint8_t>(cfg.mode));
  prefs.putString("apSsid",      cfg.apSsid);
  prefs.putString("apPass",      cfg.apPass);
  prefs.putUChar ("apCh",        cfg.apChannel);
  prefs.putUChar ("apMax",       cfg.apMaxConn);
  prefs.putBool  ("apHid",       cfg.apHidden);
  prefs.putString("staSsid",     cfg.staSsid);
  prefs.putString("staPass",     cfg.staPass);
  prefs.putString("hostname",    cfg.hostname);
  prefs.putBool  ("staFallback", cfg.staFallback);
  prefs.putBool  ("ota",         cfg.otaEnabled);
  prefs.putBool  ("mdns",        cfg.mdnsEnabled);
  prefs.putBool  ("staticIP",    cfg.staStaticIP);
  prefs.putString("staIP",       cfg.staIP);
  prefs.putString("staGW",       cfg.staGateway);
  prefs.putString("staMask",     cfg.staMask);
  prefs.putString("staDNS",      cfg.staDns);
  prefs.end();
  return true;
}

void WiFiManager::ResetConfig() {
  Preferences prefs;
  prefs.begin(WIFI_NVS_NAMESPACE, false);
  prefs.clear();
  prefs.end();
  _cfg = WiFiNetConfig{};  // Revert to compiled-in defaults
}

// =============================================================================
//  Status accessors
// =============================================================================

const WiFiNetConfig& WiFiManager::GetConfig() { return _cfg; }
bool   WiFiManager::IsConnected() { return _connected; }
String WiFiManager::GetMode()     { return _cfg.mode == SpectraWiFiMode::STA ? "STA" : "AP"; }
String WiFiManager::GetMac()      { return WiFi.macAddress(); }
int    WiFiManager::GetRSSI()     { return WiFi.RSSI(); }

String WiFiManager::GetIP() {
  // In AP mode return the soft-AP IP; in STA mode return the assigned IP.
  return _connected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
}

// =============================================================================
//  Internal helpers
// =============================================================================

// Configure a static IP address before calling WiFi.begin().
static void applyStaticIP(const WiFiNetConfig& cfg) {
  IPAddress ip, gw, mask, dns;
  if (ip.fromString(cfg.staIP) && gw.fromString(cfg.staGateway) &&
      mask.fromString(cfg.staMask)) {
    if (!dns.fromString(cfg.staDns)) dns.fromString("8.8.8.8");
    WiFi.config(ip, gw, mask, dns);
  }
}

// Register the device on the local network as hostname.local.
static void startMDNS(const char* hostname) {
  if (MDNS.begin(hostname)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[WiFi] mDNS started: http://%s.local\n", hostname);
  }
}

// Start AP mode and create a WiFi hotspot.
static void startAP(const WiFiNetConfig& cfg) {
  WiFi.mode(WIFI_AP);
  const char* pass = strlen(cfg.apPass) >= 8 ? cfg.apPass : nullptr;
  WiFi.softAP(cfg.apSsid, pass, cfg.apChannel, cfg.apHidden ? 1 : 0, cfg.apMaxConn);
  Serial.printf("[WiFi] AP started — SSID: %s  IP: %s\n",
                cfg.apSsid, WiFi.softAPIP().toString().c_str());
  _connected = true;
}

// Start station mode and attempt to join an existing network.
static void startSTA(const WiFiNetConfig& cfg) {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(cfg.hostname);
  if (cfg.staStaticIP) applyStaticIP(cfg);
  WiFi.begin(cfg.staSsid, cfg.staPass);
  _staStartMs = millis();
  _connected  = false;
  Serial.printf("[WiFi] STA connecting to: %s\n", cfg.staSsid);
}

// =============================================================================
//  Init / Update
// =============================================================================

void WiFiManager::Init() {
  if (!LoadConfig(_cfg)) {
    Serial.println("[WiFi] NVS load failed — using defaults (AP mode)");
  }

  if (_cfg.mode == SpectraWiFiMode::STA && strlen(_cfg.staSsid) > 0) {
    startSTA(_cfg);
  } else {
    startAP(_cfg);
    if (_cfg.mdnsEnabled) startMDNS(_cfg.hostname);
  }
}

void WiFiManager::Update() {
  if (_cfg.mode != SpectraWiFiMode::STA) return;

  const wl_status_t s = WiFi.status();

  if (s == WL_CONNECTED && !_connected) {
    // Just connected — log the IP and start mDNS.
    _connected = true;
    Serial.printf("[WiFi] STA connected — IP: %s\n", WiFi.localIP().toString().c_str());
    if (_cfg.mdnsEnabled) startMDNS(_cfg.hostname);

  } else if (s != WL_CONNECTED && _connected) {
    // Lost connection — attempt automatic reconnect.
    _connected = false;
    Serial.println("[WiFi] STA disconnected — reconnecting...");
    WiFi.reconnect();

  } else if (!_connected && _cfg.staFallback &&
             (millis() - _staStartMs) > WIFI_STA_TIMEOUT_MS) {
    // STA timed out — fall back to AP mode so the device stays reachable.
    Serial.println("[WiFi] STA timeout — falling back to AP mode");
    _cfg.mode = SpectraWiFiMode::AP;
    startAP(_cfg);
    if (_cfg.mdnsEnabled) startMDNS(_cfg.hostname);
  }
}
