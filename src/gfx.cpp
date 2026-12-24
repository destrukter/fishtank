// Graphics code: allow the FPU's fast reciprocal/sqrt instructions instead of exact library calls.
#pragma GCC optimize("fast-math")
#include "gfx.h"
#include "font_data.h"

namespace gfx {
uint16_t* buf = nullptr;
int stripTop = 0;
float SIN_LUT[257];
static struct SinInit {
  SinInit() { for (int i = 0; i <= 256; ++i) SIN_LUT[i] = sinf(i * 6.2831853f / 256); }
} sinInit;

namespace {
// Next code point from a UTF-8 string (only 1-3 byte sequences are needed here).
uint16_t nextChar(const char*& s) {
  uint8_t c = *s++;
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0 && *s) return ((c & 0x1F) << 6) | (*s++ & 0x3F);
  if ((c & 0xF0) == 0xE0 && s[0] && s[1]) { uint16_t v = ((c & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F); s += 2; return v; }
  return '?';
}
const font::Glyph* glyph(uint16_t code) {
  if (code >= 32 && code < 127) return &font::GLYPHS[code - 32];
  for (int i = 95; i < font::NGLYPH; ++i) if (font::GLYPHS[i].code == code) return &font::GLYPHS[i];
  return &font::GLYPHS['?' - 32];
}
inline float alphaAt(const font::Glyph* g, int gx, int gy) {
  if (gx < 0 || gx >= g->width || gy < 0 || gy >= font::LINE) return 0;
  uint8_t b = font::DATA[g->offset + gy * ((g->width + 1) / 2) + gx / 2];
  return ((gx & 1) ? (b & 15) : (b >> 4)) / 15.0f;
}
}  // namespace

int lineHeight(float scale) { return (int)(font::LINE * scale + 0.5f); }

int textWidth(const char* s, float scale) {
  float w = 0;
  while (*s) w += glyph(nextChar(s))->advance * scale;
  return (int)(w + 0.5f);
}

void text(int x, int y, const char* s, float scale, Rgb color, float alpha) {
  int h = lineHeight(scale);
  if (y + h <= stripTop || y >= stripTop + STRIP_H) {   // whole line outside this strip
    return;
  }
  float pen = x;
  const float inv = 1.0f / scale;
  while (*s) {
    const font::Glyph* g = glyph(nextChar(s));
    int gx0 = (int)(pen + g->xoff * scale), gw = (int)(g->width * scale + 1);
    for (int sy = max(y, stripTop); sy < min(y + h, stripTop + STRIP_H); ++sy) {
      float v = (sy - y + 0.5f) * inv - 0.5f;
      int vy = ffloor(v);
      float fy = v - vy;
      for (int sx = max(gx0, 0); sx < min(gx0 + gw, W); ++sx) {
        float u = (sx - gx0 + 0.5f) * inv - 0.5f;   // bilinear sample of the glyph
        int ux = ffloor(u);
        float fx = u - ux;
        float a = (alphaAt(g, ux, vy) * (1 - fx) + alphaAt(g, ux + 1, vy) * fx) * (1 - fy) +
                  (alphaAt(g, ux, vy + 1) * (1 - fx) + alphaAt(g, ux + 1, vy + 1) * fx) * fy;
        if (a > 0.02f) blend(sx, sy, color, a * alpha);
      }
    }
    pen += g->advance * scale;
  }
}

void textCentered(int cx, int y, const char* s, float scale, Rgb color, float alpha) {
  text(cx - textWidth(s, scale) / 2, y, s, scale, color, alpha);
}
}  // namespace gfx
