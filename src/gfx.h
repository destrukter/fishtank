// Drawing into the current strip buffer: shared by the aquarium, the dog and the clock.
#pragma once
#include <Arduino.h>
#include "display.h"

namespace gfx {
constexpr int STRIP_H = 20;   // rows per strip: 240 x 20 x 2 bytes = 9.6 KB buffer
using lcd::W;
using lcd::H;

// Each core draws its own strip at the same time: the target is per thread.
extern thread_local uint16_t* buf;   // current strip, byte-swapped RGB565
extern thread_local int stripTop;    // first row of the current strip

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
struct Rgb { float r, g, b; };
inline Rgb hexRgb(uint32_t c) { return {(float)(c >> 16 & 255), (float)(c >> 8 & 255), (float)(c & 255)}; }
inline uint16_t shade(Rgb c, float k) {   // k = brightness factor, clamped
  auto ch = [k](float v) { v *= k; return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
  return rgb(ch(c.r), ch(c.g), ch(c.b));
}
// Fast sine/cosine from a table (the ESP32 FPU has no fast transcendental functions).
extern float SIN_LUT[257];
inline float fsin(float x) {
  float t = x * (256.0f / 6.2831853f);
  int i = (int)t;
  if (t < i) --i;
  float f = t - i;
  i &= 255;
  return SIN_LUT[i] + (SIN_LUT[i + 1] - SIN_LUT[i]) * f;
}
inline float fcos(float x) { return fsin(x + 1.5707963f); }
// Square root without the library call (two Newton steps: ~0.01 % error, plenty for pixels).
inline float fsqrt(float x) {
  if (x <= 0) return 0;
  union { float f; uint32_t i; } u{x};
  u.i = 0x5f3759df - (u.i >> 1);
  float y = u.f;
  y *= 1.5f - 0.5f * x * y * y;
  y *= 1.5f - 0.5f * x * y * y;
  return x * y;
}
inline int ffloor(float x) { int i = (int)x; return x < i ? i - 1 : i; }
// Cheap stand-in for expf(-x), x >= 0 (soft glows only).
inline float fexpneg(float x) { return 1.0f / (1.0f + x + 0.5f * x * x); }
inline float frand(float a, float b) { return a + (b - a) * (random(10000) / 10000.0f); }

inline bool inStrip(int y) { return y >= stripTop && y < stripTop + STRIP_H; }
inline void plot(int x, int y, uint16_t c) {
  if ((unsigned)x < (unsigned)W && inStrip(y)) buf[(y - stripTop) * W + x] = __builtin_bswap16(c);
}
inline void span(int y, int xa, int xb, uint16_t c) {   // inclusive
  if (!inStrip(y)) return;
  if (xa < 0) xa = 0;
  if (xb >= W) xb = W - 1;
  uint16_t s = __builtin_bswap16(c);
  for (uint16_t *p = buf + (y - stripTop) * W + xa, *e = buf + (y - stripTop) * W + xb; p <= e; ++p) *p = s;
}
// Mix color c over what is already there; a = 0..1.
inline void blend(int x, int y, Rgb c, float a) {
  if ((unsigned)x >= (unsigned)W || !inStrip(y) || a <= 0) return;
  if (a > 1) a = 1;
  uint16_t& p = buf[(y - stripTop) * W + x];
  uint16_t o = __builtin_bswap16(p);
  float r = ((o >> 11) << 3), g = (((o >> 5) & 63) << 2), b = ((o & 31) << 3);
  p = __builtin_bswap16(rgb(r + (c.r - r) * a, g + (c.g - g) * a, b + (c.b - b) * a));
}
// Add light (for glows): brightens toward c.
inline void glow(int x, int y, Rgb c, float a) {
  if ((unsigned)x >= (unsigned)W || !inStrip(y) || a <= 0) return;
  uint16_t& p = buf[(y - stripTop) * W + x];
  uint16_t o = __builtin_bswap16(p);
  float r = ((o >> 11) << 3) + c.r * a, g = (((o >> 5) & 63) << 2) + c.g * a, b = ((o & 31) << 3) + c.b * a;
  p = __builtin_bswap16(rgb(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b));
}

// ---- text (UTF-8, DejaVu Sans Bold, 32 px line at scale 1) ----
int lineHeight(float scale);
int textWidth(const char* s, float scale);
// Draws one line with its top-left corner at (x, y). alpha scales the whole text.
void text(int x, int y, const char* s, float scale, Rgb color, float alpha = 1.0f);
void textCentered(int cx, int y, const char* s, float scale, Rgb color, float alpha = 1.0f);
// Render text coverage into an 8-bit mask (w x h, row-major) instead of the strip. Slow: for caches.
void textToMask(uint8_t* mask, int w, int h, int x, int y, const char* s, float scale);
}  // namespace gfx
