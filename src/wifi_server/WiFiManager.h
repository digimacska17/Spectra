// =============================================================================
//  WiFiManager.h — WiFi lifecycle management
//
//  Handles AP / STA mode selection, NVS persistence, mDNS advertisement,
//  station reconnection, and AP fallback.
//
//  Usage:
//    WiFiManager::Init();          // call once in setup()
//    WiFiManager::Update();        // call every loop()
// =============================================================================

#pragma once
#include "WiFiConfig.h"

namespace WiFiManager {

  // Start WiFi using the configuration saved in NVS (defaults to AP mode).
  void Init();

  // Must be called in loop(). Handles reconnection and mDNS polling.
  void Update();

  // Load WiFi configuration from NVS flash storage.
  // Returns false if NVS is unavailable or no config is saved yet.
  bool LoadConfig(WiFiNetConfig& cfg);

  // Save WiFi configuration to NVS flash storage.
  bool SaveConfig(const WiFiNetConfig& cfg);

  // Erase the saved WiFi config and reboot into default AP mode.
  void ResetConfig();

  // ── Status accessors ─────────────────────────────────────────────
  const WiFiNetConfig& GetConfig();   // Currently active configuration
  bool   IsConnected();               // True when station is associated
  String GetIP();                     // Current IP address (AP or STA)
  String GetMode();                   // "AP" or "STA"
  String GetMac();                    // Device MAC address
  int    GetRSSI();                   // Station RSSI in dBm (0 in AP mode)
}
