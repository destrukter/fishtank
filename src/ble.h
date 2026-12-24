// Bluetooth LE control. Every characteristic needs an encrypted, PIN-authenticated link.
#pragma once
#include <Arduino.h>

namespace ble {
// Service and characteristic UUIDs (the phone app uses the same ones).
constexpr const char* SERVICE_UUID = "6f1e0001-3c4b-4e0a-9d2b-5a7f1c2e8b10";
constexpr const char* CMD_UUID     = "6f1e0002-3c4b-4e0a-9d2b-5a7f1c2e8b10";   // write: text command
constexpr const char* STATE_UUID   = "6f1e0003-3c4b-4e0a-9d2b-5a7f1c2e8b10";   // read/notify: state JSON
constexpr const char* GAME_UUID    = "6f1e0004-3c4b-4e0a-9d2b-5a7f1c2e8b10";   // read/notify: game JSON

void begin(const char* deviceName);
bool nextCommand(char* out, size_t len);   // non-blocking; called from loop()
void publish(const String& stateJson);     // update the state value and notify subscribers
void publishGame(const String& gameJson);
}
