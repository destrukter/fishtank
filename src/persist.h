// Settings and game state in flash (NVS), so they survive a power-off.
// Writes are rate-limited by the callers; NVS spreads them over the flash sectors.
#pragma once
#include <Arduino.h>

namespace persist {
bool load(const char* key, void* data, size_t len);        // false if missing or the size changed
void save(const char* key, const void* data, size_t len);
}
