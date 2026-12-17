// =============================================================================
//  WiFiConfig.h — WiFi connection configuration structure
//
//  Holds all runtime WiFi parameters. The defaults below are used on first
//  boot; every field is overridden by values stored in NVS after the first
//  save from the web UI.
// =============================================================================

#pragma once
#include <Arduino.h>

// ── Default Access Point credentials ─────────────────────────────
// These apply when no saved config exists in NVS or after a factory reset.
#define WIFI_DEFAULT_AP_SSID    "Spectra-ESP32"
#define WIFI_DEFAULT_AP_PASS    ""              // Empty string = open network (no password)
#define WIFI_DEFAULT_AP_CHANNEL 6
#define WIFI_DEFAULT_AP_MAXCONN 4
#define WIFI_DEFAULT_HOSTNAME   "spectra"       // mDNS name: http://spectra.local
#define WIFI_STA_TIMEOUT_MS     12000           // Station mode: give up connecting after 12 s
#define WIFI_NVS_NAMESPACE      "wifi_cfg"      // NVS namespace for WiFi settings

// ── WiFi operating mode ───────────────────────────────────────────
// Use SpectraWiFiMode to avoid name collision with the ESP32 SDK's wifi_mode_t.
enum class SpectraWiFiMode : uint8_t {
  AP  = 0,  // Access Point — ESP32 creates its own WiFi network
  STA = 1,  // Station — ESP32 joins an existing WiFi network
};

// ── Complete WiFi configuration ───────────────────────────────────
struct WiFiNetConfig {
  SpectraWiFiMode mode = SpectraWiFiMode::AP;

  // Access Point settings
  char    apSsid[32]    = WIFI_DEFAULT_AP_SSID;
  char    apPass[64]    = WIFI_DEFAULT_AP_PASS;
  uint8_t apChannel     = WIFI_DEFAULT_AP_CHANNEL;
  uint8_t apMaxConn     = WIFI_DEFAULT_AP_MAXCONN;
  bool    apHidden      = false;  // Hide SSID from scan results

  // Station settings
  char staSsid[32]  = "";
  char staPass[64]  = "";
  char hostname[32] = WIFI_DEFAULT_HOSTNAME;
  bool staFallback  = true;   // Fall back to AP mode if STA connection fails
  bool otaEnabled   = false;  // Enable OTA firmware updates (future use)
  bool mdnsEnabled  = true;   // Advertise hostname.local via mDNS

  // Optional static IP for station mode (all empty = use DHCP)
  bool staStaticIP      = false;
  char staIP[16]        = "";
  char staGateway[16]   = "";
  char staMask[16]      = "";
  char staDns[16]       = "";
};
