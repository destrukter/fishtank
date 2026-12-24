// Graphics code: allow the FPU's fast reciprocal/sqrt instructions instead of exact library calls.
#pragma GCC optimize("fast-math")
#include "clockface.h"
#include "gfx.h"
#include <sys/time.h>

using namespace gfx;

namespace {
clockface::Style curStyle = clockface::S_DIGITAL;
char customText[clockface::TEXT_MAX + 1] = "Hello!";
uint32_t clockRgb = 0x00dcff;
int tzOffsetMin = 0;
bool timeSet = false;

// custom text layout, recomputed when the text changes
constexpr int MAX_LINES = 6;
String lines[MAX_LINES];
int nLines = 0;
float textScale = 1;
bool layoutDirty = true;
bool dirty = true;        // something changed: redraw at the next frame
int lastSecond = -1;      // second shown by the last full redraw

// The background clock changes once a minute: keep its coverage in a small mask.
constexpr int OVL_Y = 12, OVL_H = 68;
uint8_t overlayMask[OVL_H * lcd::W];
int overlayMinute = -1;   // minute rendered into the mask, -1 = invalid
uint8_t overlayRowMin[OVL_H], overlayRowMax[OVL_H];   // covered columns per row (skip empty parts)

const char* const NAMES[] = {"digital", "analog", "neon", "matrix", "text"};

// Stopwatch: a side knock starts it, the next one stops it. The result stays up for a while.
enum TimerState { T_OFF, T_RUNNING, T_STOPPED };
TimerState timerState = T_OFF;
uint32_t timerT0 = 0, timerMs = 0, timerShownUntil = 0;
int timerTenth = -1;       // tenth of a second shown by the last redraw
constexpr uint32_t RESULT_MS = 5000;   // a stopped timer shows its result this long, then the clock returns

uint32_t timerElapsed() { return timerState == T_RUNNING ? millis() - timerT0 : timerMs; }

bool localTime(struct tm& t) {
  if (!timeSet) return false;
  time_t now = time(nullptr) + tzOffsetMin * 60;
  gmtime_r(&now, &t);
  return true;
}

// Distance from point to the segment a-b.
inline float segDist(float px, float py, float ax, float ay, float bx, float by) {
  float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
  float t = l > 0 ? ((px - ax) * dx + (py - ay) * dy) / l : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  float ex = px - ax - t * dx, ey = py - ay - t * dy;
  return fsqrt(ex * ex + ey * ey);
}

// Squared distance to an axis-aligned segment (all seven-segment strokes are).
inline float segD2(float px, float py, const float e[4]) {
  float dx, dy;
  if (e[1] == e[3]) { dx = px < e[0] ? e[0] - px : px > e[2] ? px - e[2] : 0; dy = py - e[1]; }
  else { dy = py < e[1] ? e[1] - py : py > e[3] ? py - e[3] : 0; dx = px - e[0]; }
  return dx * dx + dy * dy;
}

// ---------- seven-segment digits ----------
//  aaa
// f   b
//  ggg
// e   c
//  ddd
const uint8_t SEGMENTS[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};   // bit0 = a ... bit6 = g

// Segment endpoints for a digit box (x, y, w, h), line width t; short gaps at the corners.
void segEnds(int s, float x, float y, float w, float h, float t, float e[4]) {
  float l = x + t / 2, r = x + w - t / 2, top = y + t / 2, mid = y + h / 2, bot = y + h - t / 2, g = t * 0.75f;
  switch (s) {
    case 0: e[0] = l + g; e[1] = top; e[2] = r - g; e[3] = top; break;
    case 1: e[0] = r; e[1] = top + g; e[2] = r; e[3] = mid - g; break;
    case 2: e[0] = r; e[1] = mid + g; e[2] = r; e[3] = bot - g; break;
    case 3: e[0] = l + g; e[1] = bot; e[2] = r - g; e[3] = bot; break;
    case 4: e[0] = l; e[1] = mid + g; e[2] = l; e[3] = bot - g; break;
    case 5: e[0] = l; e[1] = top + g; e[2] = l; e[3] = mid - g; break;
    default: e[0] = l + g; e[1] = mid; e[2] = r - g; e[3] = mid; break;
  }
}

// digit < 0 draws a dash (only g lit)
void sevenSeg(int digit, float x, float y, float w, float h, float t, Rgb c, bool neon) {
  uint8_t lit = digit < 0 ? 0x40 : SEGMENTS[digit];
  const float reach = neon ? 14.0f : 1.0f;
  int ya = max((int)(y - reach), stripTop), yb = min((int)(y + h + reach), stripTop + STRIP_H - 1);
  if (ya > yb) return;
  float ends[7][4];
  for (int s = 0; s < 7; ++s) segEnds(s, x, y, w, h, t, ends[s]);
  for (int py = ya; py <= yb; ++py)
    for (int px = max((int)(x - reach), 0); px <= min((int)(x + w + reach), W - 1); ++px) {
      float fx = px + 0.5f, fy = py + 0.5f, dLit2 = 1e9f, dOff2 = 1e9f;
      for (int s = 0; s < 7; ++s) {
        float d2 = segD2(fx, fy, ends[s]);
        if (lit >> s & 1) dLit2 = fminf(dLit2, d2); else dOff2 = fminf(dOff2, d2);
      }
      const float in = t / 2 + 0.5f;                         // anti-aliased edge radius
      if (neon) {
        if (dLit2 > (t / 2 + reach) * (t / 2 + reach)) continue;
        float dLit = fsqrt(dLit2);
        if (dLit > t / 2) glow(px, py, c, fexpneg((dLit - t / 2) / 4.0f) * 0.55f);
        if (dLit < in) blend(px, py, {255, 255, 255}, fminf(1, in - dLit) * 0.85f);   // white-hot core
      } else if (dLit2 < in * in) {
        blend(px, py, c, fminf(1, in - fsqrt(dLit2)));
      } else if (dOff2 < in * in) {
        blend(px, py, c, fminf(1, in - fsqrt(dOff2)) * 0.08f);                        // ghost segment
      }
    }
}

void colon(float cx, float y, float h, float r, Rgb c, bool on, bool neon) {
  for (int k = 0; k < 2; ++k) {
    float cy = y + h * (k ? 0.7f : 0.3f);
    float reach = neon ? r + 10 : r + 1;
    for (int py = max((int)(cy - reach), stripTop); py <= min((int)(cy + reach), stripTop + STRIP_H - 1); ++py)
      for (int px = (int)(cx - reach); px <= (int)(cx + reach); ++px) {
        float dx = px + 0.5f - cx, dy = py + 0.5f - cy, d = fsqrt(dx * dx + dy * dy);
        float a = on ? 1.0f : 0.15f;
        if (neon && d > r) glow(px, py, c, fexpneg((d - r) / 4.0f) * 0.5f * a);
        if (d < r + 0.5f) blend(px, py, neon ? Rgb{255, 255, 255} : c, fminf(1, r + 0.5f - d) * a);
      }
  }
}

void dateLine(int y, const struct tm& t, Rgb c, float alpha) {
  static const char* const DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  char s[32];
  snprintf(s, sizeof s, "%s  %02d.%02d.%04d", DAYS[t.tm_wday], t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
  textCentered(W / 2, y, s, 0.62f, c, alpha);
}

void noTimeHint(Rgb c) { textCentered(W / 2, 178, "Connect the app to set the time", 0.42f, c, 0.7f); }

void drawSegments(bool neon) {
  struct tm t;
  bool ok = localTime(t);
  Rgb c = hexRgb(clockRgb);
  const float w = 44, h = 84, th = neon ? 7 : 10, y = 62;
  const float xs[4] = {10, 64, 132, 186};
  int d[4] = {-1, -1, -1, -1};
  if (ok) { d[0] = t.tm_hour / 10; d[1] = t.tm_hour % 10; d[2] = t.tm_min / 10; d[3] = t.tm_min % 10; }
  for (int i = 0; i < 4; ++i) sevenSeg(d[i], xs[i], y, w, h, th, c, neon);
  colon(120, y, h, neon ? 4.5f : 5.5f, c, !ok || t.tm_sec % 2 == 0, neon);
  if (!ok) { noTimeHint(c); return; }
  // seconds as a thin bar under the digits
  int bar = 10 + (int)(220 * (t.tm_sec + 1) / 60.0f);
  for (int yy = 158; yy < 161; ++yy)
    for (int x = 10; x < 230; ++x) blend(x, yy, c, x < bar ? (neon ? 0.9f : 0.7f) : 0.12f);
  dateLine(172, t, neon ? Rgb{255, 255, 255} : c, 0.8f);
}

// ---------- dot matrix ----------
const uint8_t MATRIX_DIGITS[11][7] = {   // 5 columns per row, bit4 = left
  {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
  {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
  {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
  {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
  {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
  {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},   // dash
};

void drawMatrix() {
  struct tm t;
  bool ok = localTime(t);
  Rgb c = hexRgb(clockRgb);
  const float pitch = 9, r = 3.3f, x0 = 8, y0 = 72;
  int d[4] = {10, 10, 10, 10};
  if (ok) { d[0] = t.tm_hour / 10; d[1] = t.tm_hour % 10; d[2] = t.tm_min / 10; d[3] = t.tm_min % 10; }
  const int colStart[4] = {0, 6, 14, 20};   // column 12 holds the colon
  bool colonOn = !ok || t.tm_sec % 2 == 0;
  for (int row = 0; row < 7; ++row) {
    float cy = y0 + row * pitch + pitch / 2;
    if (cy + r < stripTop || cy - r > stripTop + STRIP_H) continue;
    for (int col = 0; col < 25; ++col) {
      bool on = false;
      for (int i = 0; i < 4; ++i)
        if (col >= colStart[i] && col < colStart[i] + 5) on = MATRIX_DIGITS[d[i]][row] >> (4 - (col - colStart[i])) & 1;
      if (col == 12) on = colonOn && (row == 2 || row == 4);
      float cx = x0 + col * pitch + pitch / 2;
      for (int py = (int)(cy - r - 1); py <= (int)(cy + r + 1); ++py)
        for (int px = (int)(cx - r - 1); px <= (int)(cx + r + 1); ++px) {
          float dx = px + 0.5f - cx, dy = py + 0.5f - cy, dd = fsqrt(dx * dx + dy * dy);
          if (dd < r + 0.5f) blend(px, py, c, fminf(1, r + 0.5f - dd) * (on ? 1.0f : 0.1f));
        }
    }
  }
  if (!ok) { noTimeHint(c); return; }
  // seconds: a row of 60 small dots
  for (int s = 0; s < 60; ++s) {
    float cx = 8 + s * (224 / 60.0f) + 1.8f, cy = 150;
    bool on = s <= t.tm_sec;
    for (int py = 148; py <= 152; ++py)
      for (int px = (int)cx - 1; px <= (int)cx + 1; ++px) blend(px, py, c, on ? 0.85f : 0.12f);
  }
  dateLine(168, t, c, 0.8f);
}

// ---------- analog ----------
void hand(float ang, float len, float tail, float width, Rgb c) {
  const float cx = 120, cy = 120;
  float sx = sinf(ang), sy = -cosf(ang);
  float ax = cx - sx * tail, ay = cy - sy * tail, bx = cx + sx * len, by = cy + sy * len;
  int ya = max((int)fminf(ay, by) - (int)width - 1, stripTop), yb = min((int)fmaxf(ay, by) + (int)width + 1, stripTop + STRIP_H - 1);
  int xa = max((int)fminf(ax, bx) - (int)width - 1, 0), xb = min((int)fmaxf(ax, bx) + (int)width + 1, W - 1);
  const float dx = bx - ax, dy = by - ay, invL = 1.0f / (dx * dx + dy * dy), in = width / 2 + 0.5f;
  for (int py = ya; py <= yb; ++py)
    for (int px = xa; px <= xb; ++px) {
      float qx = px + 0.5f - ax, qy = py + 0.5f - ay;
      float t = (qx * dx + qy * dy) * invL;
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      float ex = qx - t * dx, ey = qy - t * dy, d2 = ex * ex + ey * ey;
      if (d2 < in * in) blend(px, py, c, fminf(1, in - fsqrt(d2)));
    }
}

void drawAnalog() {
  struct tm t;
  bool ok = localTime(t);
  Rgb c = hexRgb(clockRgb);
  const float cx = 120, cy = 120, R = 108;
  // ring of minute ticks
  for (int py = max(stripTop, (int)(cy - R)); py < min(stripTop + STRIP_H, (int)(cy + R) + 1); ++py)
    for (int px = 0; px < W; ++px) {
      float dx = px + 0.5f - cx, dy = py + 0.5f - cy, rr2 = dx * dx + dy * dy;
      if (rr2 > (R + 1) * (R + 1) || rr2 < (R - 16) * (R - 16)) continue;
      float rr = fsqrt(rr2);
      if (rr > R - 1.5f) { blend(px, py, c, fminf(1, R + 1 - rr) * 0.5f); continue; }   // outer rim
      float a = atan2f(dx, -dy);                              // 0 at 12 o'clock, clockwise
      float tick = a / (6.2831853f / 60);
      int n = (int)lroundf(tick);
      float off = fabsf(tick - n) * (6.2831853f / 60) * rr;    // distance from the tick line, px
      bool hour = n % 5 == 0;
      float len = hour ? 14 : 6, wdt = hour ? 3.2f : 1.4f;
      if (rr > R - 3 - len && rr < R - 3) {
        float e = wdt / 2 + 0.5f - off;
        if (e > 0) blend(px, py, hour ? Rgb{255, 255, 255} : c, fminf(1, e) * (hour ? 1.0f : 0.6f));
      }
    }
  // 12, 3, 6, 9
  textCentered(120, 32, "12", 0.62f, c, 0.9f);
  textCentered(196, 109, "3", 0.62f, c, 0.9f);
  textCentered(120, 186, "6", 0.62f, c, 0.9f);
  textCentered(44, 109, "9", 0.62f, c, 0.9f);
  if (!ok) { noTimeHint(c); return; }
  float sec = t.tm_sec, mn = t.tm_min + sec / 60, hr = (t.tm_hour % 12) + mn / 60;
  const float TAU = 6.2831853f;
  hand(hr / 12 * TAU, 54, 10, 8, {255, 255, 255});
  hand(mn / 60 * TAU, 84, 12, 5, c);
  hand(sec / 60 * TAU, 94, 18, 2, {255, 80, 120});
  for (int py = 114; py <= 126; ++py)
    for (int px = 114; px <= 126; ++px) {
      float dx = px + 0.5f - cx, dy = py + 0.5f - cy, d = fsqrt(dx * dx + dy * dy);
      if (d < 5.5f) blend(px, py, {255, 80, 120}, fminf(1, 5.5f - d));
    }
}

// ---------- custom text ----------
void layoutText() {
  layoutDirty = false;
  static const float SCALES[] = {2.2f, 1.8f, 1.5f, 1.25f, 1.0f, 0.85f, 0.7f, 0.6f, 0.5f};
  for (float sc : SCALES) {
    // greedy word wrap at this scale
    String words = customText, line;
    int n = 0;
    bool fits = true;
    while (words.length() && fits) {
      int sp = words.indexOf(' ');
      String word = sp < 0 ? words : words.substring(0, sp);
      words = sp < 0 ? "" : words.substring(sp + 1);
      String trial = line.length() ? line + " " + word : word;
      if (textWidth(trial.c_str(), sc) <= 228) { line = trial; continue; }
      if (!line.length() || n >= MAX_LINES - 1) { fits = false; break; }   // a word too wide, or too many lines
      lines[n++] = line;
      line = word;
      if (textWidth(line.c_str(), sc) > 228) fits = false;
    }
    if (fits && line.length()) lines[n++] = line;
    if (fits && n * lineHeight(sc) <= 228) { nLines = n; textScale = sc; return; }
  }
  // fallback: one line at the smallest size, clipped
  lines[0] = customText;
  nLines = 1;
  textScale = 0.5f;
}

void drawText(float now) {   // layout happens in prepare(), single-threaded
  Rgb c = hexRgb(clockRgb);
  int lh = lineHeight(textScale);
  int y = (H - nLines * lh) / 2;
  for (int i = 0; i < nLines; ++i) textCentered(W / 2, y + i * lh, lines[i].c_str(), textScale, c);
}
}  // namespace

namespace clockface {

const char* styleName(Style s) { return s < S_NSTYLE ? NAMES[s] : "?"; }
bool parseStyle(const char* name, Style& out) {
  for (int i = 0; i < S_NSTYLE; ++i)
    if (!strcmp(name, NAMES[i])) { out = (Style)i; return true; }
  return false;
}

void setStyle(Style s) { curStyle = s; dirty = true; }
Style style() { return curStyle; }

void setText(const char* utf8) {
  strncpy(customText, utf8, TEXT_MAX);
  customText[TEXT_MAX] = 0;
  layoutDirty = true;
  dirty = true;
}
const char* text() { return customText; }

void setColor(uint32_t rgb) { clockRgb = rgb; dirty = true; }

void prepare() {
  if (layoutDirty) layoutText();
  struct tm t;
  if (!localTime(t)) return;
  int minute = t.tm_hour * 60 + t.tm_min;
  if (minute == overlayMinute) return;
  overlayMinute = minute;
  char s[8];
  snprintf(s, sizeof s, "%02d:%02d", t.tm_hour, t.tm_min);
  const float scale = 2.0f;
  textToMask(overlayMask, W, OVL_H, W / 2 - textWidth(s, scale) / 2, 2, s, scale);
  for (int r = 0; r < OVL_H; ++r) {
    int lo = W, hi = -1;
    for (int x = 0; x < W; ++x) if (overlayMask[r * W + x]) { lo = min(lo, x); hi = x; }
    overlayRowMin[r] = lo > 239 ? 239 : lo;
    overlayRowMax[r] = hi < 0 ? 0 : hi;
    if (hi < 0) overlayRowMin[r] = 1;   // empty row: min > max
  }
}
uint32_t color() { return clockRgb; }

void setTime(time_t epochUtc, int offsetMinutes) {
  struct timeval tv = {epochUtc, 0};
  settimeofday(&tv, nullptr);
  tzOffsetMin = offsetMinutes;
  timeSet = true;
  dirty = true;
  overlayMinute = -1;
}
bool timeValid() { return timeSet; }

bool localMinutes(float& m) {
  struct tm t;
  if (!localTime(t)) return false;
  m = t.tm_hour * 60 + t.tm_min + t.tm_sec / 60.0f;
  return true;
}

void invalidate() { dirty = true; }

bool timerToggle() {
  if (timerState == T_RUNNING) {
    timerMs = millis() - timerT0;
    timerState = T_STOPPED;
    timerShownUntil = millis() + RESULT_MS;
  } else {
    timerState = T_RUNNING;
    timerT0 = millis();
  }
  dirty = true;
  return timerState == T_RUNNING;
}

void timerClose() { if (timerState == T_STOPPED) { timerState = T_OFF; dirty = true; } }

const char* timerStatus() { return timerState == T_RUNNING ? "running" : timerState == T_STOPPED ? "stopped" : "off"; }

void drawTimer() {
  Rgb c = hexRgb(clockRgb);
  const bool neon = curStyle == S_NEON;
  uint32_t ms = timerElapsed(), sec = ms / 1000;
  // MM:SS up to an hour, then HH:MM
  int a = sec / 60, b = sec % 60;
  if (sec >= 3600) { a = sec / 3600; b = (sec / 60) % 60; }
  if (a > 99) a = 99;
  const float w = 44, h = 84, th = neon ? 7 : 10, y = 52;
  const float xs[4] = {10, 64, 132, 186};
  int d[4] = {a / 10, a % 10, b / 10, b % 10};
  for (int i = 0; i < 4; ++i) sevenSeg(d[i], xs[i], y, w, h, th, c, neon);
  colon(120, y, h, neon ? 4.5f : 5.5f, c, true, neon);
  char s[24];
  if (sec < 3600) snprintf(s, sizeof s, "%lu.%lu s", (unsigned long)sec, (unsigned long)(ms / 100 % 10));
  else snprintf(s, sizeof s, "%lu min", (unsigned long)(sec / 60));
  textCentered(W / 2, 150, s, 0.75f, neon ? Rgb{255, 255, 255} : c, 0.9f);
  textCentered(W / 2, 186, timerState == T_RUNNING ? "TIMER  -  knock side to stop" : "STOPPED", 0.42f, c, 0.7f);
  // running: a dot circling once per second
  if (timerState == T_RUNNING) {
    float ang = (ms % 1000) / 1000.0f * 6.2832f;
    float cx = 120 + fsin(ang) * 112, cy = 120 - fcos(ang) * 112;
    for (int py = max(stripTop, (int)cy - 4); py <= min(stripTop + STRIP_H - 1, (int)cy + 4); ++py)
      for (int px = (int)cx - 4; px <= (int)cx + 4; ++px) {
        float dx = px + 0.5f - cx, dy = py + 0.5f - cy, dd = dx * dx + dy * dy;
        if (dd < 9) blend(px, py, c, 1);
      }
  }
}

bool needsRedraw() {
  if (timerState == T_STOPPED && (int32_t)(millis() - timerShownUntil) > 0) { timerState = T_OFF; dirty = true; }
  if (timerState == T_RUNNING) return dirty || (int)(timerElapsed() / 100) != timerTenth;
  if (dirty) return true;
  if (timerState == T_STOPPED) return false;
  if (curStyle == S_TEXT || !timeSet) return false;   // nothing moves
  return time(nullptr) % 60 != lastSecond;
}

void drawn() {
  dirty = false;
  timerTenth = timerElapsed() / 100;
  lastSecond = time(nullptr) % 60;
}

void draw(float now) {
  if (timerState != T_OFF) { drawTimer(); return; }
  switch (curStyle) {
    case S_DIGITAL: drawSegments(false); break;
    case S_NEON: drawSegments(true); break;
    case S_MATRIX: drawMatrix(); break;
    case S_ANALOG: drawAnalog(); break;
    case S_TEXT: drawText(now); break;
    default: break;
  }
}

void drawOverlay(bool onSky) {
  if (overlayMinute < 0) return;
  Rgb c = hexRgb(clockRgb);
  float alpha = 0.35f / 255;
  if (onSky) {                       // the garden sky is not black: lighter, stronger, with a shadow
    c = {c.r + (255 - c.r) * 0.55f, c.g + (255 - c.g) * 0.55f, c.b + (255 - c.b) * 0.55f};
    alpha = 0.8f / 255;
  }
  constexpr int SH = 2;              // shadow offset, down and right
  for (int y = max(stripTop, OVL_Y); y < min(stripTop + STRIP_H, OVL_Y + OVL_H + SH); ++y) {
    int r = y - OVL_Y;
    if (onSky && r >= SH) {
      const int rs = r - SH;
      const uint8_t* m = overlayMask + rs * W;
      for (int x = overlayRowMin[rs] + SH; x <= min(W - 1, overlayRowMax[rs] + SH); ++x)
        if (m[x - SH]) blend(x, y, {0, 0, 0}, m[x - SH] * (0.55f / 255));
    }
    if (r >= OVL_H) continue;
    const uint8_t* m = overlayMask + r * W;
    for (int x = overlayRowMin[r]; x <= overlayRowMax[r]; ++x)
      if (m[x]) blend(x, y, c, m[x] * alpha);
  }
}

}  // namespace clockface
