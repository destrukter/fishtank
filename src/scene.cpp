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

float fallSpeed = 14.0f;   // px/s; kibble for the dog falls faster than fish flakes

void pelletsUpdate(float dt) {
  for (auto& p : pellets) {
    if (!p.alive) continue;
    p.age += dt;
    if (p.y < GROUND_Y) p.y = fminf(GROUND_Y, p.y + dt * fallSpeed);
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

// ---------- dog: a white Shih Tzu walking on the tank floor ----------
// Local coordinates (before scaling): lx forward (head at +), ly up is negative, 0 = floor.
enum DogState { WALK, STAND, SIT, EAT, HOP };
struct Dog {
  float x = 120, face = 1, scale = 1.3f;
  int dir = 1;
  DogState state = STAND;
  float stateTime = 2, targetX = 120;
  float gait = 0, wag = 0, wagSpeed = 6, sit = 0, hop = 0, hopT = 0, eat = 0, blink = 0, nextBlink = 3;
  bool tongue = false;
  Pellet* meal = nullptr;
} dog;

constexpr float DOG_FLOOR = H - 4;
constexpr float DOG_HEAD_X = 26;   // head center, local

inline float dogHeadScreenX() { return dog.x + dog.face * DOG_HEAD_X * dog.scale; }

void dogSet(DogState s, float t) { dog.state = s; dog.stateTime = t; }

void dogUpdate(float dt) {
  Dog& d = dog;
  d.stateTime -= dt;
  d.wag += dt * d.wagSpeed;
  d.blink -= dt;
  d.nextBlink -= dt;
  if (d.nextBlink <= 0) { d.blink = 0.15f; d.nextBlink = frand(2.5f, 6); }

  // food on (or near) the floor wins over everything except a hop
  if (d.state != HOP && d.state != EAT) {
    Pellet* best = nullptr;
    float bestD = 1e9f;
    for (auto& p : pellets)
      if (p.alive && p.y > GROUND_Y - 30) {
        float dd = fabsf(p.x - dogHeadScreenX());
        if (dd < bestD) { bestD = dd; best = &p; }
      }
    if (best) {
      d.meal = best;
      // stand so the head ends up over the pellet
      int want = best->x > d.x ? 1 : -1;
      if (fabsf(best->x - d.x) > DOG_HEAD_X * d.scale * 1.4f || want == d.dir) d.dir = want;
      d.targetX = best->x - d.dir * DOG_HEAD_X * d.scale;
      if (d.state != WALK) dogSet(WALK, 10);
    }
  }

  switch (d.state) {
    case WALK: {
      float dx = d.targetX - d.x;
      if (fabsf(dx) > 3) d.dir = dx > 0 ? 1 : -1;
      float speed = d.meal ? 45 : 28;
      if (fabsf(dx) <= 2 && fabsf(d.face - d.dir) < 0.05f) {
        if (d.meal && d.meal->alive && fabsf(d.meal->x - dogHeadScreenX()) < 8) dogSet(EAT, 1.2f);
        else { d.meal = nullptr; random(100) < 40 ? dogSet(SIT, frand(3, 7)) : dogSet(STAND, frand(1.5f, 4)); }
      } else {
        d.x += d.face * speed * dt * fminf(1.0f, fabsf(dx) / 6);
        d.gait += dt * speed * 0.35f;
      }
      d.wagSpeed = d.meal ? 14 : 7;
      break;
    }
    case EAT:
      d.eat = fminf(1, d.eat + dt * 5);
      d.wagSpeed = 16;
      if (d.stateTime < 0.6f && d.meal && d.meal->alive) d.meal->alive = false;   // munch
      if (d.stateTime <= 0) { d.meal = nullptr; dogSet(STAND, 1.0f); d.tongue = true; }
      break;
    case HOP:
      d.hopT += dt;
      d.hop = sinf(fminf(d.hopT / 0.45f, 1.0f) * 3.14159f) * 18;
      d.wagSpeed = 18;
      if (d.hopT >= 0.45f) { d.hop = 0; dogSet(STAND, 1.5f); }
      break;
    case SIT:
    case STAND:
      d.wagSpeed = d.state == SIT ? 4 : 7;
      if (d.stateTime <= 0) {
        d.tongue = random(100) < 35;
        d.targetX = frand(55, W - 55);
        dogSet(WALK, 20);
      }
      break;
  }
  if (d.state != EAT) d.eat = fmaxf(0, d.eat - dt * 4);
  d.sit += ((d.state == SIT ? 1.0f : 0.0f) - d.sit) * fminf(1, dt * 4);
  d.face = d.face < d.dir ? fminf(d.face + dt * 2.5f, d.dir) : fmaxf(d.face - dt * 2.5f, d.dir);
  d.x = fminf(fmaxf(d.x, 40), W - 40);
}

void dogHop() {
  if (dog.state == HOP) return;
  dog.hopT = 0;
  dog.tongue = true;
  dog.meal = nullptr;
  dogSet(HOP, 1);
}

// fur color: slightly warm white, darker toward the bottom, gray at the outline
inline uint16_t fur(float k) { return shade({250, 248, 240}, k); }

void dogDraw() {
  const Dog& d = dog;
  const float s = d.scale;
  float fc = d.face;
  if (fabsf(fc) < 0.15f) fc = fc < 0 ? -0.15f : 0.15f;
  const float walking = d.state == WALK ? 1.0f : 0.0f;
  const float bounce = walking * fabsf(sinf(d.gait)) * 1.5f;
  const float baseY = DOG_FLOOR - d.hop;
  // the body tips back when sitting; the head rises a little and dips when eating
  const float tilt = -0.32f * d.sit;
  const float ct = cosf(tilt), st = sinf(tilt);
  const float headY = -46 - bounce - 4 * d.sit + 12 * d.eat, headX = DOG_HEAD_X + 3 * d.eat;
  const float tailAng = sinf(d.wag) * 0.45f;
  const float turnDark = 0.7f + 0.3f * fabsf(d.face);
  const bool blink = d.blink > 0;

  int xa = (int)(d.x - 46 * s) - 1, xb = (int)(d.x + 46 * s) + 1;
  int ya = max((int)(baseY - 74 * s) - 1, stripTop), yb = min((int)baseY + 1, stripTop + STRIP_H - 1);
  xa = max(xa, 0); xb = min(xb, W - 1);

  for (int sy = ya; sy <= yb; ++sy) {
    const float ly = (sy + 0.5f - baseY) / s;
    for (int sx = xa; sx <= xb; ++sx) {
      const float lx = (sx + 0.5f - d.x) / (fc * s);
      uint16_t c = 0;
      bool hit = false;

      // ---- head group (drawn on top of everything) ----
      float hx = lx - headX, hy = ly - headY;
      // eyes (3/4 view, both visible), big and dark
      for (int e = 0; e < 2 && !hit; ++e) {
        float ex = hx - (e ? 7.5f : -1.0f), ey = hy + 1.5f;
        if (blink) {
          if (fabsf(ey) < 0.7f && fabsf(ex) < 3.0f) { c = rgb(40, 30, 30); hit = true; }
        } else if (ex * ex + ey * ey < 10.5f) {
          bool shine = (ex + 1.0f) * (ex + 1.0f) + (ey + 1.2f) * (ey + 1.2f) < 1.3f;
          c = shine ? rgb(255, 255, 255) : rgb(25, 18, 18);
          hit = true;
        }
      }
      if (!hit) {   // nose
        float nx = hx - 10.5f, ny = hy - 4.5f;
        if (nx * nx * 1.2f + ny * ny < 6.5f) {
          c = (nx + 0.8f) * (nx + 0.8f) + (ny + 0.9f) * (ny + 0.9f) < 0.9f ? rgb(120, 110, 110) : rgb(15, 10, 10);
          hit = true;
        }
      }
      if (!hit && d.tongue && d.state != EAT) {   // little pink tongue
        float tx = hx - 10.0f, ty = hy - 10.5f;
        if (tx * tx + ty * ty * 0.6f < 4.5f) { c = rgb(255, 120, 150); hit = true; }
      }
      if (!hit) {   // bow on the topknot
        float bx = hx - 1.0f, by = hy + 18.5f;
        if ((fabsf(bx) - 3.0f) * (fabsf(bx) - 3.0f) / 9.0f + by * by / 5.0f < 1.0f || bx * bx + by * by < 2.2f) {
          c = bx * bx + by * by < 2.2f ? rgb(200, 40, 110) : rgb(255, 90, 160);
          hit = true;
        }
      }
      if (!hit) {   // long ear, cream colored, hanging behind the eyes; sways with the walk
        float sway = sinf(d.gait) * 1.5f * walking;
        float ex = hx + 10.0f - sway * (hy + 6) / 14, ey = hy - 4.0f;
        float de = ex * ex / 26.0f + ey * ey / 170.0f;
        if (de < 1.0f) {
          float strand = 0.97f + 0.03f * sinf(ex * 2.6f);
          c = shade({250, 236, 212}, (de > 0.8f ? 0.8f : 1.0f) * strand * (1.0f - 0.1f * (ey + 13) / 26) * turnDark);
          hit = true;
        }
      }
      if (!hit) {   // beard / mustache under the muzzle
        float mx = hx - 6.0f, my = hy - 8.0f;
        float dm = mx * mx / 64.0f + my * my / 49.0f;
        if (dm < 1.0f) {
          c = fur((0.97f + 0.03f * sinf(mx * 2.4f)) * (dm > 0.85f ? 0.8f : 1.0f) * turnDark);
          hit = true;
        }
      }
      if (!hit) {   // fluffy round head, topknot on top
        float dh = (hx * hx + hy * hy) / (15.5f * 15.5f);
        float tk = (hx - 1) * (hx - 1) / 30.0f + (hy + 15) * (hy + 15) / 25.0f;
        if (dh < 1.0f || tk < 1.0f) {
          float edge = dh < 1.0f ? dh : tk;
          c = fur((edge > 0.86f ? 0.78f : 1.0f - 0.06f * (hy / 14)) * turnDark);
          hit = true;
        }
      }

      // ---- body group (tilted when sitting) ----
      if (!hit) {
        float px = lx + 4, py = ly + 10;                       // pivot near the hips
        float bx = px * ct - py * st - 4, by = px * st + py * ct - 10;
        // plume tail curling up over the back, wagging
        float tx = bx + 22, ty = by + 34;
        float ca = cosf(tailAng), sa = sinf(tailAng);
        float rx = tx * ca - ty * sa, ry = tx * sa + ty * ca;
        float tr = sqrtf(rx * rx + ry * ry);
        if (tr > 5 && tr < 16 && ry < 2 && rx > -14 && rx < 10) {
          float fluff = 0.97f + 0.03f * sinf(tr * 1.6f);
          c = fur((tr > 14.5f || tr < 6.5f ? 0.75f : 1.0f) * fluff * turnDark);
          hit = true;
        }
        // body
        float ex = (bx + 2) / 26.0f, ey = (by + 24) / 15.0f;
        float db = ex * ex + ey * ey;
        if (!hit && db < 1.0f) {
          c = fur((db > 0.9f && ey < 0 ? 0.8f : 1.0f - 0.1f * ey) * turnDark);
          hit = true;
        }
        // long coat hanging down almost to the floor, wavy hem
        if (!hit && by > -24 && fabsf(bx + 3) < 25 + (by + 24) * 0.12f) {
          float hem = -3.5f + 1.3f * sinf(bx * 0.8f + d.gait * 1.5f) - 3.0f * d.sit * (bx > 0);
          if (by < hem) {
            float strand = 0.95f + 0.05f * sinf(bx * 2.3f);
            bool rim = fabsf(bx + 3) > 23.5f + (by + 24) * 0.12f || by > hem - 1.2f;
            c = fur((rim ? 0.75f : 0.98f - 0.1f * (by + 24) / 20) * strand * turnDark);
            hit = true;
          }
        }
        // paws peeking out under the hem, moving with the gait
        if (!hit && ly > -5) {
          const float pawX[4] = {-20, -11, 7, 15};
          for (int i = 0; i < 4 && !hit; ++i) {
            float step = walking * sinf(d.gait + (i & 1 ? 3.14159f : 0) + (i < 2 ? 1.6f : 0)) * 3.0f;
            float lift = walking * fmaxf(0, sinf(d.gait + (i & 1 ? 3.14159f : 0) + (i < 2 ? 1.6f : 0))) * 1.5f;
            float ex2 = (lx - pawX[i] - step) / 3.6f, ey2 = (ly + 2.0f + lift) / 2.3f;
            float dp = ex2 * ex2 + ey2 * ey2;
            if (dp < 1.0f) { c = fur((dp > 0.6f ? 0.7f : 0.92f) * turnDark); hit = true; }
          }
        }
      }
      if (hit) plot(sx, sy, c);
    }
  }
  // soft shadow on the sand
  for (int x = (int)(d.x - 30 * s); x <= (int)(d.x + 30 * s); ++x) plot(x, H - 2, rgb(25, 20, 15));
}

scene::Mode mode = scene::FISH;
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

void setMode(Mode m) {
  mode = m;
  fallSpeed = m == DOG ? 70.0f : 14.0f;
  for (auto& p : pellets) p.alive = false;
}
Mode getMode() { return mode; }

void tap() {   // a single knock on the tank
  if (mode == DOG) { dogHop(); return; }
  for (auto& f : fish) {   // startled: dart away for a moment
    f.dir = random(2) ? 1 : -1;
    f.speed = f.baseSpeed * 3.0f;
    f.timer = 0.8f;
  }
}

void update(float dt) {
  now += dt;
  pelletsUpdate(dt);
  if (mode == FISH) for (auto& f : fish) fishUpdate(f, dt);
  else dogUpdate(dt);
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
  if (mode == FISH) {
    for (auto& f : fish) fishDraw(f);
    for (auto& b : bubbles) bubbleDraw(b);
  } else {
    for (auto& b : bubbles) bubbleDraw(b);
    dogDraw();
  }
}

}  // namespace scene
