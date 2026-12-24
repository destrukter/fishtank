// Graphics code: allow the FPU's fast reciprocal/sqrt instructions instead of exact library calls.
#pragma GCC optimize("fast-math")
#include "scene.h"
#include "gfx.h"
#include "clockface.h"
#include <math.h>

namespace {
using namespace gfx;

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
float groundY = GROUND_Y;  // where food comes to rest

void pelletsUpdate(float dt) {
  for (auto& p : pellets) {
    if (!p.alive) continue;
    p.age += dt;
    if (p.y < groundY) p.y = fminf(groundY, p.y + dt * fallSpeed);
    if (p.age > PELLET_LIFE) p.alive = false;
  }
}

void pelletDraw(const Pellet& p) {
  if (!p.alive) return;
  float fade = p.age > PELLET_LIFE - 5 ? (PELLET_LIFE - p.age) / 5 : 1;   // dissolve
  float wob = p.y < groundY ? sinf(now * 4.0f + p.x) * 1.2f : 0;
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
  int xa = ffloor(f.x + fminf(front * fc, back * fc)) - 1;
  int xb = -ffloor(-(f.x + fmaxf(front * fc, back * fc))) + 1;
  int ya = ffloor(cy - b * 1.5f) - 1, yb = -ffloor(-(cy + b * 1.3f + fabsf(wag))) + 1;
  if (ya < stripTop) ya = stripTop;
  if (yb >= stripTop + STRIP_H) yb = stripTop + STRIP_H - 1;
  if (xa < 0) xa = 0;
  if (xb >= W) xb = W - 1;
  // A fish seen edge-on (turning) is a bit darker, which reads as depth.
  const float turnDark = 0.55f + 0.45f * fabsf(f.face);

  const float invFc = 1.0f / fc, invA = 1.0f / a, invB = 1.0f / b;
  const float invFin = 1.0f / (a * 0.8f), invTail = 1.0f / tailLen;
  for (int sy = ya; sy <= yb; ++sy) {
    const float ly = sy + 0.5f - cy;
    for (int sx = xa; sx <= xb; ++sx) {
      const float lx = (sx + 0.5f - f.x) * invFc;
      // eye
      float ex = lx - eyeX, ey = ly - eyeY;
      if (ex * ex + ey * ey <= eyeR * eyeR) {
        float px = ex - eyeR * 0.25f;
        bool pupil = px * px + ey * ey <= eyeR * eyeR * 0.3f;
        plot(sx, sy, pupil ? rgb(0, 0, 0) : rgb(240, 240, 240));
        continue;
      }
      // body
      float nx = (lx - bc) * invA, ny = ly * invB;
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
        float v = (lx - (bc - a * 0.55f)) * invFin;       // 0 back .. 1 front
        float top = -b * (0.9f + 0.55f * (1.0f - v));
        if (ly >= top) { plot(sx, sy, shade(f.color, 0.6f * turnDark)); continue; }
      }
      // tail: widens backward, swings with the wag, forked at the end
      if (lx <= tailBase && lx >= tailEnd) {
        float u = (tailBase - lx) * invTail;                  // 0 base .. 1 end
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
      float dx = x + 0.5f - bx, dy = y + 0.5f - b.y, d = fsqrt(dx * dx + dy * dy);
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

constexpr float DOG_FLOOR = H - 9;   // paws on the grass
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
      if (p.alive && p.y > groundY - 30) {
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
  const float bounce = walking * fabsf(fsin(d.gait)) * 1.5f;
  const float baseY = DOG_FLOOR - d.hop;
  // the body tips back when sitting; the head rises a little and dips when eating
  const float tilt = -0.32f * d.sit;
  const float ct = fcos(tilt), st = fsin(tilt);
  const float headY = -46 - bounce - 4 * d.sit + 12 * d.eat, headX = DOG_HEAD_X + 3 * d.eat;
  const float tailAng = fsin(d.wag) * 0.45f;
  const float turnDark = 0.7f + 0.3f * fabsf(d.face);
  const bool blink = d.blink > 0;

  int xa = (int)(d.x - 46 * s) - 1, xb = (int)(d.x + 46 * s) + 1;
  int ya = max((int)(baseY - 74 * s) - 1, stripTop), yb = min((int)baseY + 1, stripTop + STRIP_H - 1);
  xa = max(xa, 0); xb = min(xb, W - 1);

  const float invX = 1.0f / (fc * s), invS = 1.0f / s;
  float pawCx[4], pawLift[4];   // paw positions depend only on the walk phase
  {
    const float pawX[4] = {-20, -11, 7, 15};
    for (int i = 0; i < 4; ++i) {
      float ph = fsin(d.gait + (i & 1 ? 3.14159f : 0) + (i < 2 ? 1.6f : 0));
      pawCx[i] = pawX[i] + walking * ph * 3.0f;
      pawLift[i] = walking * fmaxf(0, ph) * 1.5f;
    }
  }
  for (int sy = ya; sy <= yb; ++sy) {
    const float ly = (sy + 0.5f - baseY) * invS;
    for (int sx = xa; sx <= xb; ++sx) {
      const float lx = (sx + 0.5f - d.x) * invX;
      uint16_t c = 0;
      bool hit = false;

      // ---- head group (drawn on top of everything) ----
      float hx = lx - headX, hy = ly - headY;
      const bool farHead = hx * hx + hy * hy > 26.0f * 26.0f;   // everything of the head lies within 26
      // eyes (3/4 view, both visible), big and dark
      for (int e = 0; !farHead && e < 2 && !hit; ++e) {
        float ex = hx - (e ? 7.5f : -1.0f), ey = hy + 1.5f;
        if (blink) {
          if (fabsf(ey) < 0.7f && fabsf(ex) < 3.0f) { c = rgb(40, 30, 30); hit = true; }
        } else if (ex * ex + ey * ey < 10.5f) {
          bool shine = (ex + 1.0f) * (ex + 1.0f) + (ey + 1.2f) * (ey + 1.2f) < 1.3f;
          c = shine ? rgb(255, 255, 255) : rgb(25, 18, 18);
          hit = true;
        }
      }
      if (!hit && !farHead) {   // nose
        float nx = hx - 10.5f, ny = hy - 4.5f;
        if (nx * nx * 1.2f + ny * ny < 6.5f) {
          c = (nx + 0.8f) * (nx + 0.8f) + (ny + 0.9f) * (ny + 0.9f) < 0.9f ? rgb(120, 110, 110) : rgb(15, 10, 10);
          hit = true;
        }
      }
      if (!hit && !farHead && d.tongue && d.state != EAT) {   // little pink tongue
        float tx = hx - 10.0f, ty = hy - 10.5f;
        if (tx * tx + ty * ty * 0.6f < 4.5f) { c = rgb(255, 120, 150); hit = true; }
      }
      if (!hit && !farHead) {   // bow on the topknot
        float bx = hx - 1.0f, by = hy + 18.5f;
        if ((fabsf(bx) - 3.0f) * (fabsf(bx) - 3.0f) / 9.0f + by * by / 5.0f < 1.0f || bx * bx + by * by < 2.2f) {
          c = bx * bx + by * by < 2.2f ? rgb(200, 40, 110) : rgb(255, 90, 160);
          hit = true;
        }
      }
      if (!hit && !farHead) {   // long ear, cream colored, hanging behind the eyes; sways with the walk
        float sway = fsin(d.gait) * 1.5f * walking;
        float ex = hx + 10.0f - sway * (hy + 6) / 14, ey = hy - 4.0f;
        float de = ex * ex / 26.0f + ey * ey / 170.0f;
        if (de < 1.0f) {
          float strand = 0.97f + 0.03f * fsin(ex * 2.6f);
          c = shade({250, 236, 212}, (de > 0.8f ? 0.8f : 1.0f) * strand * (1.0f - 0.1f * (ey + 13) / 26) * turnDark);
          hit = true;
        }
      }
      if (!hit && !farHead) {   // beard / mustache under the muzzle
        float mx = hx - 6.0f, my = hy - 8.0f;
        float dm = mx * mx / 64.0f + my * my / 49.0f;
        if (dm < 1.0f) {
          c = fur((0.97f + 0.03f * fsin(mx * 2.4f)) * (dm > 0.85f ? 0.8f : 1.0f) * turnDark);
          hit = true;
        }
      }
      if (!hit && !farHead) {   // fluffy round head, topknot on top
        float dh = (hx * hx + hy * hy) / (15.5f * 15.5f);
        float tk = (hx - 1) * (hx - 1) / 30.0f + (hy + 15) * (hy + 15) / 25.0f;
        if (dh < 1.0f || tk < 1.0f) {
          float edge = dh < 1.0f ? dh : tk;
          c = fur((edge > 0.86f ? 0.78f : 1.0f - 0.06f * (hy / 14)) * turnDark);
          hit = true;
        }
      }

      // ---- body group (tilted when sitting) ----
      if (!hit && ly > -58) {
        float px = lx + 4, py = ly + 10;                       // pivot near the hips
        float bx = px * ct - py * st - 4, by = px * st + py * ct - 10;
        // plume tail curling up over the back, wagging
        float tx = bx + 22, ty = by + 34;
        float ca = fcos(tailAng), sa = fsin(tailAng);
        float rx = tx * ca - ty * sa, ry = tx * sa + ty * ca;
        float tr2 = rx * rx + ry * ry;
        if (tr2 > 25 && tr2 < 256 && ry < 2 && rx > -14 && rx < 10) {
          c = fur((tr2 > 210 || tr2 < 42 ? 0.75f : 1.0f) * turnDark);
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
          float hem = -3.5f + 1.3f * fsin(bx * 0.8f + d.gait * 1.5f) - 3.0f * d.sit * (bx > 0);
          if (by < hem) {
            float strand = 0.95f + 0.05f * fsin(bx * 2.3f);
            bool rim = fabsf(bx + 3) > 23.5f + (by + 24) * 0.12f || by > hem - 1.2f;
            c = fur((rim ? 0.75f : 0.98f - 0.1f * (by + 24) / 20) * strand * turnDark);
            hit = true;
          }
        }
        // paws peeking out under the hem, moving with the gait
        if (!hit && ly > -5) {
          for (int i = 0; i < 4 && !hit; ++i) {
            float ex2 = (lx - pawCx[i]) * (1 / 3.6f), ey2 = (ly + 2.0f + pawLift[i]) * (1 / 2.3f);
            float dp = ex2 * ex2 + ey2 * ey2;
            if (dp < 1.0f) { c = fur((dp > 0.6f ? 0.7f : 0.92f) * turnDark); hit = true; }
          }
        }
      }
      if (hit) plot(sx, sy, c);
    }
  }
  // soft shadow on the sand
  for (int x = (int)(d.x - 28 * s); x <= (int)(d.x + 28 * s); ++x) blend(x, (int)DOG_FLOOR + 1, {0, 0, 0}, 0.5f);
}

// ---------- night garden (dog mode background) ----------
inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
constexpr int GRASS_TOP = H - 16;

// ---- day and night: follows the local time once the app has set it ----
// daylight: 0 night .. 1 day, fades over 6-7 h and 19-20 h. Sun arcs over the sky 6-20 h,
// the moon 19-7 h. Bright areas stop looking transparent in the cube, so the day sky stays dark.
enum SkyMode { SKY_AUTO, SKY_DAY, SKY_NIGHT };
SkyMode skyMode = SKY_AUTO;
float daylight = 0, sunX = -100, sunY = 0, moonX = 204, moonY = 100, sunA = 0, moonA = 1;

void skyPrepare() {
  float m;
  bool known = clockface::localMinutes(m);
  if (skyMode == SKY_DAY || (skyMode == SKY_AUTO && !known)) m = skyMode == SKY_DAY ? 13 * 60 : 0;
  if (skyMode == SKY_NIGHT) m = 0;
  auto ramp = [](float v, float a, float b) { return v <= a ? 0.0f : v >= b ? 1.0f : (v - a) / (b - a); };
  daylight = ramp(m, 360, 420) * (1 - ramp(m, 1140, 1200));
  // arcs: x from left to right, rising from behind the grass, highest at noon / midnight
  // (kept below the background clock); the grass hides them at both ends
  const float low = GRASS_TOP + 16, high = 92;
  float sf = (m - 360) / 840.0f;                                    // 6:00 .. 20:00
  sunA = sf > -0.02f && sf < 1.02f ? 1 : 0;
  sunX = 18 + 204 * sf;
  sunY = low - (low - high) * fsin(3.14159f * fminf(fmaxf(sf, 0), 1));
  float nf = (m >= 1140 ? m - 1140 : m + 300) / 720.0f;              // 19:00 .. 7:00
  moonA = (nf > -0.02f && nf < 1.02f ? 1 : 0) * (1 - daylight * 0.6f);
  moonX = 18 + 204 * nf;
  moonY = low - (low - high) * fsin(3.14159f * fminf(fmaxf(nf, 0), 1));
}

// Sun and moon never change shape: coverage and glow are computed once.
constexpr int MOON_R = 15, MOON_BOX = 2 * (MOON_R + 8);
constexpr int SUN_R = 13, SUN_BOX = 2 * (SUN_R + 14);
uint8_t moonBody[MOON_BOX * MOON_BOX], moonGlow[MOON_BOX * MOON_BOX];
uint8_t sunBody[SUN_BOX * SUN_BOX], sunGlow[SUN_BOX * SUN_BOX];

void moonInit() {
  for (int j = 0; j < MOON_BOX; ++j)
    for (int i = 0; i < MOON_BOX; ++i) {
      float dx = i + 0.5f - MOON_BOX / 2, dy = j + 0.5f - MOON_BOX / 2, d = sqrtf(dx * dx + dy * dy);
      float ex = dx - 8, ey = dy + 5, d2 = sqrtf(ex * ex + ey * ey);
      float body = 0, gl = 0;
      if (d < MOON_R + 0.5f && d2 > MOON_R - 2) body = fminf(1, MOON_R + 0.5f - d) * fminf(1, d2 - MOON_R + 2.5f);
      else if (d >= MOON_R) gl = 0.06f * expf(-(d - MOON_R) / 4);
      moonBody[j * MOON_BOX + i] = (uint8_t)(body * 255 + 0.5f);
      moonGlow[j * MOON_BOX + i] = (uint8_t)(gl * 255 * 4 + 0.5f);   // stored x4 for precision
    }
  for (int j = 0; j < SUN_BOX; ++j)
    for (int i = 0; i < SUN_BOX; ++i) {
      float dx = i + 0.5f - SUN_BOX / 2, dy = j + 0.5f - SUN_BOX / 2, d = sqrtf(dx * dx + dy * dy);
      float ang = atan2f(dy, dx);
      float rays = 0.5f + 0.5f * cosf(ang * 12);                    // 12 soft rays in the halo
      float body = d < SUN_R + 0.5f ? fminf(1, SUN_R + 0.5f - d) : 0;
      float gl = d >= SUN_R ? (0.35f * expf(-(d - SUN_R) / 3) + 0.25f * rays * expf(-(d - SUN_R) / 7)) : 0;
      sunBody[j * SUN_BOX + i] = (uint8_t)(body * 255 + 0.5f);
      sunGlow[j * SUN_BOX + i] = (uint8_t)(fminf(gl, 1) * 255 + 0.5f);
    }
}

void spriteDraw(const uint8_t* body, const uint8_t* glw, int box, float cx, float cy, Rgb cb, Rgb cg,
                float a, float glowScale) {
  if (a <= 0.01f) return;
  const int x0 = (int)cx - box / 2, y0 = (int)cy - box / 2;
  for (int y = max(stripTop, y0); y < min(min(stripTop + STRIP_H, y0 + box), GRASS_TOP); ++y)
    for (int i = 0; i < box; ++i) {
      int k = (y - y0) * box + i;
      if (body[k]) blend(x0 + i, y, cb, body[k] * (a / 255));
      else if (glw[k]) glow(x0 + i, y, cg, glw[k] * (a * glowScale / 255));
    }
}

void skyDraw() {
  if (daylight > 0.01f) {                                           // dark blue day sky
    for (int y = max(stripTop, 0); y < min(stripTop + STRIP_H, GRASS_TOP); ++y) {
      float t = y / (float)GRASS_TOP;
      span(y, 0, W - 1, shade({(float)(10 + 30 * t), (float)(40 + 50 * t), (float)(95 + 45 * t)}, daylight * 0.75f));
    }
  }
  const float night = 1 - daylight;
  if (night > 0.05f)
    for (int i = 0; i < 46; ++i) {   // twinkling stars
      uint32_t h = hash32(i * 7919 + 13);
      int x = h % W, y = (h >> 8) % 150;
      if (!inStrip(y)) continue;
      float k = 0.25f + 0.3f * (0.5f + 0.5f * fsin(now * (1.0f + (h >> 20 & 7) * 0.3f) + i));
      blend(x, y, {255, 255, 230}, fminf(1, k * (1 + (h >> 28 & 1))) * night);
    }
  spriteDraw(moonBody, moonGlow, MOON_BOX, moonX, moonY, {255, 240, 190}, {255, 240, 190}, moonA, 0.25f);
  // the sun turns orange near the horizon
  float low = 1 - fminf(1, fmaxf(0, GRASS_TOP - sunY) / 70.0f);
  Rgb sc = {255, 230 - 90 * low, 120 - 90 * low};
  spriteDraw(sunBody, sunGlow, SUN_BOX, sunX, sunY, sc, sc, sunA, 1.0f);
}

// ---- clouds and butterflies, by day ----
struct Cloud { float x, y, speed, size; };
Cloud clouds[] = {{40, 40, 4.0f, 1.0f}, {170, 62, 2.6f, 0.75f}};

void cloudsDraw() {
  if (daylight < 0.02f) return;
  static const float CX[5] = {-14, -5, 6, 15, 1}, CY[5] = {2, -5, -7, 1, 4}, CR[5] = {8, 10, 11, 8, 9};
  for (auto& c : clouds) {
    float x = fmodf(c.x + now * c.speed, W + 80) - 40;
    for (int y = max(stripTop, (int)(c.y - 20 * c.size)); y <= min(stripTop + STRIP_H - 1, (int)(c.y + 14 * c.size)); ++y)
      for (int px = (int)(x - 28 * c.size); px <= (int)(x + 28 * c.size); ++px) {
        float dx = (px + 0.5f - x) / c.size, dy = (y + 0.5f - c.y) / c.size;
        float best = 0;
        for (int k = 0; k < 5; ++k) {
          float ex = dx - CX[k], ey = dy - CY[k], e = CR[k] - fsqrt(ex * ex + ey * ey);
          if (e > best) best = e;
        }
        if (best > 0) blend(px, y, {235, 240, 250}, fminf(1, best * 0.6f) * 0.8f * daylight * (0.8f + 0.2f * (dy < 0)));
      }
  }
}

struct Butterfly { float x0, y0, ax, ay, fx, fy, phase; Rgb wing; };
Butterfly butterflies[] = {
  {90, 150, 55, 22, 0.07f, 0.13f, 0, {255, 150, 40}},
  {180, 130, 35, 28, 0.09f, 0.11f, 2, {120, 190, 255}},
};

void butterfliesDraw() {
  if (daylight < 0.05f) return;
  for (auto& b : butterflies) {
    float x = b.x0 + b.ax * fsin(now * b.fx * 6.28f + b.phase), y = b.y0 + b.ay * fsin(now * b.fy * 6.28f + b.phase * 1.7f);
    y += fsin(now * 9 + b.phase) * 1.5f;                           // fluttering bob
    float flap = 0.25f + 0.75f * fabsf(fsin(now * 14 + b.phase));  // wing width
    for (int py = max(stripTop, (int)y - 6); py <= min(stripTop + STRIP_H - 1, (int)y + 6); ++py)
      for (int px = (int)x - 8; px <= (int)x + 8; ++px) {
        float dx = px + 0.5f - x, dy = py + 0.5f - y;
        if (fabsf(dx) < 0.8f && fabsf(dy) < 3.5f) { blend(px, py, {40, 25, 20}, daylight); continue; }   // body
        float wx = (fabsf(dx) - 3.2f * flap) / (3.4f * flap + 0.4f);
        float upper = wx * wx + (dy + 1.8f) * (dy + 1.8f) / 9.0f, lower = wx * wx * 1.6f + (dy - 2.2f) * (dy - 2.2f) / 4.5f;
        if (upper < 1 || lower < 1) blend(px, py, b.wing, daylight * (upper < 0.35f ? 0.75f : 1.0f));
      }
  }
}


void kennelDraw() {
  const int x0 = 12, x1 = 76, base = GRASS_TOP + 4, wallTop = base - 42, apex = base - 66, cx = (x0 + x1) / 2;
  for (int y = max(stripTop, apex - 2); y <= min(stripTop + STRIP_H - 1, base); ++y) {
    if (y >= wallTop) {   // planked walls, arched door
      for (int x = x0 + 3; x <= x1 - 3; ++x) {
        float k = ((y - wallTop) % 9 == 0) ? 0.55f : 0.8f - 0.2f * (y - wallTop) / 42.0f;
        float dx = x + 0.5f - cx, dyTop = y - (base - 22);
        bool door = fabsf(dx) < 11 && (y > base - 22 || dx * dx + dyTop * dyTop < 121);
        plot(x, y, door ? rgb(12, 6, 4) : shade({150, 72, 40}, k));
      }
    }
    // roof: overhanging triangle with a darker edge
    float half = (y - apex) * 0.92f + 2;
    if (y >= apex && y <= wallTop + 3) {
      int xa = (int)(cx - half), xb = (int)(cx + half);
      for (int x = xa; x <= xb; ++x) {
        bool edge = x - xa < 3 || xb - x < 3 || y > wallTop;
        plot(x, y, edge ? rgb(90, 25, 20) : shade({170, 45, 35}, 0.85f - 0.25f * (y - apex) / 24.0f));
      }
    }
  }
  // name plate over the door
  for (int y = max(stripTop, base - 36); y <= min(stripTop + STRIP_H - 1, base - 31); ++y)
    span(y, cx - 9, cx + 9, rgb(230, 210, 160));
}

// Grass: blade layout and lawn texture are fixed, computed once; only the sway moves.
constexpr int LAWN_ROWS = H - GRASS_TOP;
uint8_t bladeH[W];          // blade height above the lawn, 0 = no blade in this column
uint16_t lawn[LAWN_ROWS][W];
float bladeSway[W];         // per frame, from prepareFrame()

void grassInit() {
  for (int x = 0; x < W; ++x) {
    uint32_t h = hash32(x * 31 + 7);
    bladeH[x] = (h & 1) ? 0 : 3 + (h >> 1 & 7);
    for (int r = 0; r < LAWN_ROWS; ++r) {
      float k = 0.5f - 0.25f * r / 16.0f + 0.12f * ((hash32(x * 977 + (GRASS_TOP + r) * 131) >> 28) / 15.0f);
      lawn[r][x] = __builtin_bswap16(shade({40, 140, 50}, k));
    }
  }
}

void grassPrepare() {
  for (int x = 0; x < W; ++x) bladeSway[x] = fsin(now * 1.3f + x * 0.15f) * 0.8f;
}

void grassDraw() {
  for (int y = max(stripTop, GRASS_TOP - 11); y < min(H, stripTop + STRIP_H); ++y) {
    if (y >= GRASS_TOP) {                                       // lawn: copy the fixed texture
      memcpy(buf + (y - stripTop) * W, lawn[y - GRASS_TOP], W * 2);
      continue;
    }
    const int above = GRASS_TOP - y;
    for (int x = 0; x < W; ++x) {                               // blades lean with the sway
      int bh = bladeH[x];
      if (bh < above) continue;
      int bx = x + (int)(bladeSway[x] * above / bh);
      plot(bx, y, shade({60, 170, 70}, 0.5f + 0.4f * above / bh));
    }
  }
}

void flowersDraw() {
  static const float FX[] = {150, 168, 212, 230};
  static const float FH[] = {18, 12, 22, 14};
  static const Rgb FC[] = {{255, 120, 180}, {255, 255, 255}, {120, 160, 255}, {255, 200, 80}};
  static const float PX[5] = {0.0f, 2.85f, 1.76f, -1.76f, -2.85f};   // petal centers, radius 3
  static const float PY[5] = {-3.0f, -0.93f, 2.43f, 2.43f, -0.93f};
  for (int i = 0; i < 4; ++i) {
    float sway = fsin(now * 1.1f + i * 1.7f) * 1.5f;
    float topY = GRASS_TOP + 2 - FH[i], hx = FX[i] + sway;
    if (topY - 6 >= stripTop + STRIP_H || GRASS_TOP + 2 < stripTop) continue;
    for (int y = (int)topY; y <= GRASS_TOP + 2; ++y)            // stem
      plot((int)(FX[i] + sway * (GRASS_TOP + 2 - y) / FH[i]), y, rgb(40, 130, 50));
    const uint16_t petal = shade(FC[i], 0.9f), middle = rgb(255, 220, 60);
    for (int y = max(stripTop, (int)topY - 6); y <= min(stripTop + STRIP_H - 1, (int)topY + 6); ++y)
      for (int x = (int)hx - 6; x <= (int)hx + 6; ++x) {
        float dx = x + 0.5f - hx, dy = y + 0.5f - topY;
        if (dx * dx + dy * dy < 3.5f) { plot(x, y, middle); continue; }
        for (int k = 0; k < 5; ++k) {
          float ex = dx - PX[k], ey = dy - PY[k];
          if (ex * ex + ey * ey < 6.5f) { plot(x, y, petal); break; }
        }
      }
  }
}

struct Firefly { float x0, y0, ax, ay, fx, fy, phase; };
Firefly flies[] = {
  {60, 110, 40, 25, 0.21f, 0.33f, 0}, {170, 90, 50, 30, 0.17f, 0.27f, 2},
  {120, 150, 60, 20, 0.13f, 0.41f, 4}, {200, 140, 25, 35, 0.23f, 0.19f, 1},
  {35, 170, 25, 15, 0.31f, 0.23f, 3}, {140, 60, 45, 20, 0.11f, 0.29f, 5},
};

void firefliesDraw() {
  for (auto& f : flies) {
    float x = f.x0 + f.ax * sinf(now * f.fx * 6.28f + f.phase), y = f.y0 + f.ay * sinf(now * f.fy * 6.28f + f.phase * 1.3f);
    float pulse = (0.5f + 0.5f * fsin(now * 2.2f + f.phase * 2)) * (1 - daylight);
    if (pulse < 0.15f) continue;
    for (int py = max(stripTop, (int)y - 6); py <= min(stripTop + STRIP_H - 1, (int)y + 6); ++py)
      for (int px = (int)x - 6; px <= (int)x + 6; ++px) {
        float dx = px + 0.5f - x, dy = py + 0.5f - y, d2 = dx * dx + dy * dy;
        glow(px, py, {200, 255, 90}, pulse * (d2 < 1.7f ? 1.0f : 0.5f / (1.0f + d2 * 0.35f)));
      }
  }
}

scene::Mode mode = scene::FISH;
bool overlay = false;
uint32_t parts = 0xFFFFFFFF;   // which parts render() draws (all, except while profiling)
inline bool part(int i) { return parts >> i & 1; }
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
  moonInit();
  grassInit();
  randomSeed(esp_random());
  for (int i = 0; i < NFISH; ++i) fishStart(fish[i], i);
  for (auto& b : bubbles) bubbleSpawn(b, true);
}

void setMode(Mode m) {
  mode = m;
  fallSpeed = m == DOG ? 70.0f : 14.0f;
  groundY = m == DOG ? DOG_FLOOR - 1 : GROUND_Y;
  for (auto& p : pellets) p.alive = false;
  clockface::invalidate();
}
Mode getMode() { return mode; }

bool setSky(const char* m) {
  if (!strcmp(m, "auto")) skyMode = SKY_AUTO;
  else if (!strcmp(m, "day")) skyMode = SKY_DAY;
  else if (!strcmp(m, "night")) skyMode = SKY_NIGHT;
  else return false;
  return true;
}
const char* getSky() { return skyMode == SKY_AUTO ? "auto" : skyMode == SKY_DAY ? "day" : "night"; }

bool needsFrame() { return mode != CLOCK || clockface::needsRedraw(); }
void frameDone() { if (mode == CLOCK) clockface::drawn(); }
void setOverlay(bool on) { overlay = on; }
bool getOverlay() { return overlay; }

void tap() {   // a single knock on the tank
  if (mode == CLOCK) return;
  if (mode == DOG) { dogHop(); return; }
  for (auto& f : fish) {   // startled: dart away for a moment
    f.dir = random(2) ? 1 : -1;
    f.speed = f.baseSpeed * 3.0f;
    f.timer = 0.8f;
  }
}

void update(float dt) {
  now += dt;
  if (mode == CLOCK) return;
  pelletsUpdate(dt);
  if (mode == FISH) {
    for (auto& f : fish) fishUpdate(f, dt);
    for (auto& b : bubbles) {
      b.y -= b.speed * dt;
      if (b.y < -b.r - 2) bubbleSpawn(b, false);
    }
  } else {
    dogUpdate(dt);
  }
}

void prepareFrame() {
  clockface::prepare();
  if (mode == DOG) { grassPrepare(); skyPrepare(); }
}

void render(int top, uint16_t* out) {
  gfx::buf = out;
  gfx::stripTop = top;
  memset(out, 0, W * STRIP_H * 2);   // black: dark areas look transparent in the cube
  switch (mode) {
    case CLOCK:
      if (part(0)) clockface::draw(now);
      break;
    case FISH:
      if (overlay && part(0)) clockface::drawOverlay();
      if (part(1)) for (auto& w : weeds) weedDraw(w);
      if (part(2)) groundDraw();
      if (part(3)) for (auto& p : pellets) pelletDraw(p);
      if (part(4)) for (auto& f : fish) fishDraw(f);
      if (part(5)) for (auto& b : bubbles) bubbleDraw(b);
      break;
    case DOG:
      if (part(1)) skyDraw();
      if (part(1)) cloudsDraw();
      if (overlay && part(0)) clockface::drawOverlay();
      if (part(2)) kennelDraw();
      if (part(3)) flowersDraw();
      if (part(4)) grassDraw();
      if (part(5)) for (auto& p : pellets) pelletDraw(p);
      if (part(6)) dogDraw();
      if (part(7)) { firefliesDraw(); butterfliesDraw(); }
      break;
  }
}

String profile() {
  static const char* const NAMES[3][8] = {
    {"overlay", "weeds", "ground", "food", "fish", "bubbles", nullptr, nullptr},
    {"overlay", "sky+clouds", "kennel", "flowers", "grass", "food", "dog", "flies"},
    {"clock", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
  };
  uint16_t* tmp = (uint16_t*)malloc(W * STRIP_H * 2);
  if (!tmp) return "no memory";
  prepareFrame();
  String out;
  auto frame = [&]() {
    uint32_t t0 = micros();
    for (int y = 0; y < H; y += STRIP_H) render(y, tmp);
    return micros() - t0;
  };
  parts = 0;
  uint32_t base = frame();   // clearing the strips only
  out += "clear=" + String(base / 1000.0f, 1);
  for (int i = 0; i < 8; ++i) {
    const char* n = NAMES[mode][i];
    if (!n) continue;
    parts = 1u << i;
    uint32_t t = frame();
    out += String(" ") + n + "=" + String((t > base ? t - base : 0) / 1000.0f, 1);
  }
  parts = 0xFFFFFFFF;
  out += " all=" + String(frame() / 1000.0f, 1) + " ms (one core)";
  free(tmp);
  return out;
}

}  // namespace scene
