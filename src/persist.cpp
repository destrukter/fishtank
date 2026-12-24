#include "persist.h"
#include <Preferences.h>

namespace persist {

bool load(const char* key, void* data, size_t len) {
  Preferences p;
  if (!p.begin("tank", true)) return false;
  bool ok = p.getBytesLength(key) == len && p.getBytes(key, data, len) == len;
  p.end();
  return ok;
}

void save(const char* key, const void* data, size_t len) {
  Preferences p;
  if (!p.begin("tank", false)) return;
  p.putBytes(key, data, len);
  p.end();
}

}  // namespace persist
