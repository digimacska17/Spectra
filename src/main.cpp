// =============================================================================
//  Spectra — TCS3448 Spectral Sensor · ESP32 WiFi Web Interface
//
//  Entry point. Initialises the sensor, WiFi stack, and HTTP server, then
//  runs the acquisition loop. Every completed spectral sample is pushed to
//  connected browsers via Server-Sent Events (SSE).
//
//  Build flags (platformio.ini):
//    -D ENABLE_WIFI   Include WiFi web server (default ON)
// =============================================================================

#include <Arduino.h>

#include "SerialCommand/SerialCommand.h"
#include "TCS3448Manager/TCS3448Manager.h"
#include "nvs_manager/nvs_manager.h"
#include "wifi_server/WiFiManager.h"
#include "wifi_server/WebServer.h"

void setup() {
  Serial.begin(115200);
  delay(250);
  Serial.println(F("Spectra TCS3448 — WiFi Web"));

  // Restore sensor configuration from NVS flash storage.
  // If nothing is saved yet the sensor starts with its compiled-in defaults.
  TCS3448Config config;
  const auto restored = NVSManager::Load(config);
  Serial.printf("[NVS] restore: %s%s\n",
      NVSManager::ResultName(restored),
      restored == NVSManager::Result::Ok ? "" : " (using defaults)");

  // Initialise the TCS3448 sensor over I2C.
  TCS3448Manager::Init(config);

  // Start WiFi (AP or STA mode depending on saved NVS config).
  WiFiManager::Init();

  // Start the HTTP server and register all REST + SSE routes.
  SpectralWebServer::Init();
}

void loop() {
  // Keep WiFi reconnection logic and mDNS running.
  WiFiManager::Update();

  // Send SSE heartbeat if no clients have received data recently.
  SpectralWebServer::Update();

  // Poll the sensor. Update() returns true once per completed measurement cycle.
  static TCS3448Sample sample;
  if (TCS3448Manager::Update(sample)) {
    SpectralWebServer::PushSample(sample);
    SpectralWebServer::PushStatus(TCS3448Manager::GetStatus());
  }

  // Handle any commands typed into the serial monitor.
  processSerialCommands();
  delay(1);
}
