// =============================================================================
//  WebServer.h — Async HTTP + SSE web server for the Spectra UI
//
//  Serves index.html from LittleFS and exposes a REST API so the browser can
//  control the sensor, retrieve captures, and manage calibration. Live data is
//  pushed to connected clients over a persistent Server-Sent Events stream.
//
//  Call sequence:
//    SpectralWebServer::Init();     // register routes and start the server
//    SpectralWebServer::Update();   // call every loop() for SSE heartbeats
//
//  To push data to connected browsers call the Push* functions from loop()
//  whenever new information is available.
// =============================================================================

#pragma once

#include "../TCS3448Manager/TCS3448Manager.h"

namespace SpectralWebServer {

  // Register all HTTP routes, load calibration from NVS, and start the server.
  void Init();

  // Must be called in loop(). Sends SSE heartbeats to keep connections alive.
  void Update();

  // Push a new spectral sample to all connected SSE clients.
  // Calibration (dark subtraction, white normalisation, scale factors) is
  // applied here before the data is serialised and sent.
  void PushSample(const TCS3448Sample& sample);

  // Push an updated device status to all connected SSE clients.
  void PushStatus(const TCS3448Status& status);

  // Push updated sensor configuration to all connected SSE clients.
  void PushConfig(const TCS3448Config& config, bool valid, uint16_t adcFullScale);
}
