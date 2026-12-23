#include "scene.h"
#include "display.h"
#include <math.h>

namespace {
using lcd::W;
using lcd::H;
using scene::STRIP_H;

// ---------- colors ----------
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
struct Rgb { float r, g, b; };
uint16_t shade(Rgb c, float k) {   // k = brightness factor, clamped
  auto ch = [k](float v) { v *= k; return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
  return rgb(ch(c.r), ch(c.g), ch(c.b));
}

// ---------- strip buffer access ----------
uint16_t* buf;
int stripTop;   // first row of the current strip

inline void plot(int x, int y, uint16_t c) {
  if ((unsigned)x < (unsigned)W && y >= stripTop && y < stripTop + STRIP_H)
    buf[(y - stripTop) * W + x] = __builtin_bswap16(c);
}
inline void span(int y, int xa, int xb, uint16_t c) {   // inclusive
  if (y < stripTop || y >= stripTop + STRIP_H) return;
  if (xa < 0) xa = 0;
  if (xb >= W) xb = W - 1;
  uint16_t s = __builtin_bswap16(c);
  for (uint16_t* p = buf + (y - stripTop) * W + xa, *e = buf + (y - stripTop) * W + xb; p <= e; ++p) *p = s;
}
inline float frand(float a, float b) { return a + (b - a) * (random(10000) / 10000.0f); }

float now = 0;   // scene time in seconds

// ---------- fish ----------
struct Fish {
  char name[scene::FISH_NAME_MAX + 1];
  Rgb color;
  float len;        // total length in pixels
  float baseSpeed;  // px/s
  float x, y, targetY, speed;
  int dir;          // +1 right, -1 left
  float face;       // -1..1, eases toward dir; |face| < 1 while turning
  float phase, bob, timer;
  float notice;     // seconds before this fish notices a new pellet
};

Fish fish[] = {
  {"Fred",   {0, 220, 255},  72, 28},
  {"Koi",    {255, 120, 20}, 54, 36},
  {"Violet", {255, 80, 200}, 38, 46},
};
constexpr int NFISH = sizeof fish / sizeof fish[0];

void fishStart(Fish& f, int i) {
  f.x = 50 + i * 70;
  f.y = f.targetY = 50 + i * 45;
  f.speed = f.baseSpeed;
  f.dir = (i & 1) ? -1 : 1;
  f.face = f.dir;
  f.phase = frand(0, 6.28f);
  f.bob = frand(0, 6.28f);
  f.timer = frand(2, 5);
  f.notice = frand(1.0f, 2.5f);
}

// ---------- food ----------
struct Pellet { float x, y, age; bool alive; };
constexpr int NPELLET = 10;
constexpr float GROUND_Y = H - 7, PELLET_LIFE = 30;
Pellet pellets[NPELLET];

void pelletsUpdate(float dt) {
  for (auto& p : pellets) {
    if (!p.alive) continue;
    p.age += dt;
    if (p.y < GROUND_Y) p.y = fminf(GROUND_Y, p.y + dt * 14.0f);
    if (p.age > PELLET_LIFE) p.alive = false;
  }
}

void pelletDraw(const Pellet& p) {
  if (!p.alive) return;
  float fade = p.age > PELLET_LIFE - 5 ? (PELLET_LIFE - p.age) / 5 : 1;   // dissolve
  float wob = p.y < GROUND_Y ? sinf(now * 4.0f + p.x) * 1.2f : 0;
  int x = (int)(p.x + wob), y = (int)p.y;
  uint16_t c = shade({230, 150, 60}, fade), d = shade({150, 80, 30}, fade);
  plot(x, y, c); plot(x + 1, y, c); plot(x, y + 1, d); plot(x + 1, y + 1, d);
}

inline float headX(const Fish& f) { return f.x + f.face * f.len * 0.48f; }

// Swim toward the nearest pellet; returns true while chasing.
bool fishChase(Fish& f, float dt) {
  Pellet* best = nullptr;
  float bestD = 1e9f, hx = headX(f);
  for (auto& p : pellets)
    if (p.alive && p.age >= f.notice) {
      float d = fabsf(p.x - hx) + fabsf(p.y - f.y);
      if (d < bestD) { bestD = d; best = &p; }
    }
  if (!best) return false;
  float dx = best->x - f.x;
  if (fabsf(dx) > f.len * 0.3f) f.dir = dx > 0 ? 1 : -1;
  f.targetY = best->y;
  f.speed = f.baseSpeed * 1.7f;
  float ex = best->x - hx, ey = best->y - f.y, r = fmaxf(5.0f, f.len * 0.15f);
  if (ex * ex + ey * ey < r * r && fabsf(f.face) > 0.5f) best->alive = false;   // gulp
  f.timer = 1.0f;                   // calm down shortly after the food is gone
  return true;
}

void fishUpdate(Fish& f, float dt) {
  bool chasing = fishChase(f, dt);
  if (!chasing) f.timer -= dt;
  if (!chasing && f.timer <= 0) {   // new plan every few seconds
    f.timer = frand(3, 8);
    f.targetY = frand(30, 170);
    f.speed = f.baseSpeed * frand(0.6f, 1.4f);
    if (random(100) < 30) f.dir = -f.dir;
  }
  float margin = f.len * 0.5f;      // keep the head on screen
  if (f.dir > 0 && f.x > W - margin) f.dir = -1;
  if (f.dir < 0 && f.x < margin) f.dir = 1;

  float step = dt * 2.0f;           // a turn takes about a second
  f.face = f.face < f.dir ? fminf(f.face + step, f.dir) : fmaxf(f.face - step, f.dir);
  f.x += f.face * f.speed * dt;
  f.y += (f.targetY - f.y) * fminf(1.0f, dt * (chasing ? 2.0f : 0.5f));
  f.y = fminf(fmaxf(f.y, f.len * 0.25f), GROUND_Y - f.len * 0.15f);
  f.phase += dt * (4.0f + f.speed * 0.12f);
}

// Local fish coordinates: lx forward (head at +), ly down, origin at the fish's x/y.
void fishDraw(const Fish& f) {
  const float L = f.len;
  const float a = L * 0.36f, b = L * 0.22f;        // body half-length / half-height
  const float bc = L * 0.12f;                      // body center
  const float tailBase = bc - a * 0.8f, tailLen = L * 0.32f;
  const float tailEnd = tailBase - tailLen;
  const float wag = sinf(f.phase) * b * 0.55f;
  const float eyeX = bc + a * 0.55f, eyeY = -b * 0.18f, eyeR = fmaxf(1.6f, b * 0.24f);
  const float cy = f.y + sinf(now * 1.3f + f.bob) * 2.0f;

  float fc = f.face;                               // squash while turning
  if (fabsf(fc) < 0.12f) fc = fc < 0 ? -0.12f : 0.12f;
  const float front = bc + a, back = tailEnd;
  int xa = (int)floorf(f.x + fminf(front * fc, back * fc)) - 1;
  int xb = (int)ceilf(f.x + fmaxf(front * fc, back * fc)) + 1;
  int ya = (int)floorf(cy - b * 1.5f) - 1, yb = (int)ceilf(cy + b * 1.3f + fabsf(wag)) + 1;
  if (ya < stripTop) ya = stripTop;
  if (yb >= stripTop + STRIP_H) yb = stripTop + STRIP_H - 1;
  if (xa < 0) xa = 0;
  if (xb >= W) xb = W - 1;
  // A fish seen edge-on (turning) is a bit darker, which reads as depth.
  const float turnDark = 0.55f + 0.45f * fabsf(f.face);

  for (int sy = ya; sy <= yb; ++sy) {
    const float ly = sy + 0.5f - cy;
    for (int sx = xa; sx <= xb; ++sx) {
      const float lx = (sx + 0.5f - f.x) / fc;
      // eye
      float ex = lx - eyeX, ey = ly - eyeY;
      if (ex * ex + ey * ey <= eyeR * eyeR) {
        float px = ex - eyeR * 0.25f;
        bool pupil = px * px + ey * ey <= eyeR * eyeR * 0.3f;
        plot(sx, sy, pupil ? rgb(0, 0, 0) : rgb(240, 240, 240));
        continue;
      }
      // body
      float nx = (lx - bc) / a, ny = ly / b;
      float d = nx * nx + ny * ny;
      if (d <= 1.0f) {
        float k = 1.05f + 0.25f * ny;                         // lighter belly, darker back
        if (fabsf(lx - (bc + a * 0.3f)) < 0.9f && d < 0.8f) k *= 0.6f;   // gill line
        if (d > 0.85f) k *= 0.8f;                             // outline
        plot(sx, sy, shade(f.color, k * turnDark));
        continue;
      }
      // dorsal fin, on top of the body toward the back
      if (ly < 0 && lx > bc - a * 0.55f && lx < bc + a * 0.25f) {
        float v = (lx - (bc - a * 0.55f)) / (a * 0.8f);       // 0 back .. 1 front
        float top = -b * (0.9f + 0.55f * (1.0f - v));
        if (ly >= top) { plot(sx, sy, shade(f.color, 0.6f * turnDark)); continue; }
      }
      // tail: widens backward, swings with the wag, forked at the end
      if (lx <= tailBase && lx >= tailEnd) {
        float u = (tailBase - lx) / tailLen;                  // 0 base .. 1 end
        float c = wag * u * u;
        float hh = b * (0.2f + 0.85f * u);
        float dy = fabsf(ly - c);
        if (dy <= hh && !(u > 0.75f && dy < (u - 0.75f) * b * 2.4f))
          plot(sx, sy, shade(f.color, (0.75f - 0.2f * u) * turnDark));
      }
    }
  }
}

// ---------- seaweed ----------
struct Weed { float x, height, phase, width; Rgb color; };
Weed weeds[] = {
  {22, 120, 0.0f, 4.0f, {20, 160, 60}},
  {40, 80, 1.7f, 3.0f, {40, 200, 80}},
  {120, 60, 3.1f, 3.0f, {30, 180, 70}},
  {190, 140, 4.4f, 4.5f, {20, 150, 50}},
  {214, 95, 2.2f, 3.5f, {60, 210, 90}},
};

void weedDraw(const Weed& w) {
  int top = H - (int)w.height;
  for (int y = max(top, stripTop); y < min(H, stripTop + STRIP_H); ++y) {
    float t = (H - y) / w.height;                            // 0 base .. 1 tip
    float sway = sinf(now * 1.1f + w.phase + t * 2.6f) * 14.0f * t
               + sinf(now * 2.3f + w.phase * 2.0f + t * 5.0f) * 2.0f * t;
    float hw = w.width * (1.0f - 0.75f * t);
    float cx = w.x + sway;
    span(y, (int)(cx - hw), (int)(cx + hw), shade(w.color, 0.55f + 0.6f * t));
    // a darker vein down the middle
    plot((int)cx, y, shade(w.color, 0.35f + 0.4f * t));
  }
}

// ---------- ground ----------
void groundDraw() {
  for (int y = max(H - 5, stripTop); y < min(H, stripTop + STRIP_H); ++y)
    for (int x = 0; x < W; ++x) {
      uint32_t h = (x * 374761393u + y * 668265263u) ^ 0x5bd1e995;   // fixed speckle
      h = (h ^ (h >> 13)) * 1274126177u;
      float k = 0.25f + 0.25f * ((h >> 24) / 255.0f) - 0.04f * (H - 1 - y);
      plot(x, y, shade({200, 160, 100}, k));
    }
}

// ---------- bubbles ----------
struct Bubble { float x0, y, r, speed, phase; };
constexpr int NBUB = 12;
Bubble bubbles[NBUB];

void bubbleSpawn(Bubble& b, bool anywhere) {
  // most bubbles come from a stream at the right, the rest from random spots
  b.x0 = random(100) < 60 ? frand(150, 160) : frand(10, W - 10);
  b.r = frand(1.5f, 4.0f);
  b.y = anywhere ? frand(0, H) : H + b.r;
  b.speed = frand(18, 40) + b.r * 4;
  b.phase = frand(0, 6.28f);
}

void bubbleDraw(const Bubble& b) {
  float bx = b.x0 + sinf(now * 3.0f + b.phase) * 2.5f;
  int ya = max((int)(b.y - b.r) - 1, stripTop), yb = min((int)(b.y + b.r) + 1, stripTop + STRIP_H - 1);
  for (int y = ya; y <= yb; ++y)
    for (int x = (int)(bx - b.r) - 1; x <= (int)(bx + b.r) + 1; ++x) {
      float dx = x + 0.5f - bx, dy = y + 0.5f - b.y, d = sqrtf(dx * dx + dy * dy);
      if (d > b.r) continue;
      if (d > b.r - 1.2f) plot(x, y, rgb(140, 200, 255));               // rim
      else if (dx < 0 && dy < 0 && d < b.r * 0.6f && d > b.r * 0.2f)
        plot(x, y, rgb(230, 245, 255));                                  // highlight
    }
}
}  // namespace

namespace scene {

int fishCount() { return NFISH; }
const char* fishName(int i) { return fish[i].name; }
uint32_t fishColor(int i) {
  return ((uint32_t)fish[i].color.r << 16) | ((uint32_t)fish[i].color.g << 8) | (uint32_t)fish[i].color.b;
}
int fishSize(int i) { return (int)fish[i].len; }

void setFishName(int i, const char* name) {
  strncpy(fish[i].name, name, FISH_NAME_MAX);
  fish[i].name[FISH_NAME_MAX] = 0;
}
void setFishColor(int i, uint32_t rgb) {
  fish[i].color = {(float)((rgb >> 16) & 255), (float)((rgb >> 8) & 255), (float)(rgb & 255)};
}
void setFishSize(int i, int len) {
  fish[i].len = constrain(len, FISH_SIZE_MIN, FISH_SIZE_MAX);
  fish[i].baseSpeed = 20 + (FISH_SIZE_MAX - fish[i].len) * 0.4f;   // small fish are quicker
}

int feed(int n) {
  int dropped = 0;
  for (auto& p : pellets)
    if (!p.alive && dropped < n) {
      p = {frand(40, W - 40), frand(-12, 0), 0, true};
      ++dropped;
    }
  return dropped;
}

void begin() {
  randomSeed(esp_random());
  for (int i = 0; i < NFISH; ++i) fishStart(fish[i], i);
  for (auto& b : bubbles) bubbleSpawn(b, true);
}

void update(float dt) {
  now += dt;
  pelletsUpdate(dt);
  for (auto& f : fish) fishUpdate(f, dt);
  for (auto& b : bubbles) {
    b.y -= b.speed * dt;
    if (b.y < -b.r - 2) bubbleSpawn(b, false);
  }
}

void render(int top, uint16_t* out) {
  buf = out;
  stripTop = top;
  memset(buf, 0, W * STRIP_H * 2);   // black: dark areas look transparent in the cube
  for (auto& w : weeds) weedDraw(w);
  groundDraw();
  for (auto& p : pellets) pelletDraw(p);
  for (auto& f : fish) fishDraw(f);
  for (auto& b : bubbles) bubbleDraw(b);
}

}  // namespace scene
