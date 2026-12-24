// Graphics code: allow the FPU's fast reciprocal/sqrt instructions instead of exact library calls.
#pragma GCC optimize("fast-math")
#include "aquarium.h"
#include "gfx.h"
#include "persist.h"
#include <math.h>

namespace aquarium {
const Species SPECIES[NSPECIES] = {
  {"starter", "Starter fish", 0, 0, 1},
  {"clown", "Clownfish", 15, 5, 2},
  {"angel", "Angelfish", 40, 15, 3},
  {"betta", "Betta", 80, 30, 5},
  {"koi", "Golden koi", 150, 60, 8},
};
}

namespace {
using namespace gfx;
using aquarium::DAY_SECONDS;
using aquarium::MAX_FISH;
using aquarium::SPECIES;

float now = 0;                  // animation time
double gameSec = 0;             // game clock: running time in seconds, saved
int32_t coins = 0;
double trimmedAt = 0;           // game time of the last trim
float sinceSave = 0;
bool saveSoon = false;
float respawnIn = -1;
bool autoStarter = true;        // a free starter fish appears in an empty tank, unless one was removed by hand

constexpr float GROUND_Y = H - 7;
constexpr float STARVING = 0.75f;   // fraction of a day without food

// ---------- fish ----------
enum FishState : uint8_t { ALIVE, DYING, SKELETON };
struct Fish {
  // saved
  uint8_t species;
  FishState state;
  char name[aquarium::FISH_NAME_LEN + 1];
  uint32_t color;               // starter fish only
  double born, lastFed;         // game seconds
  // animation
  float x, y, targetY, speed, face, phase, bob, timer, notice, dieT;
  int dir;
  bool entering;                // swimming in from the side, not on screen yet
};
Fish fish[MAX_FISH];
int nFish = 0;

float ageDays(const Fish& f) { return (float)((gameSec - f.born) / DAY_SECONDS); }
float hunger(const Fish& f) { return (float)((gameSec - f.lastFed) / DAY_SECONDS); }
int value(const Fish& f) { return SPECIES[f.species].startValue + (int)ageDays(f) * SPECIES[f.species].perDay; }
// Fish grow from 55 % to full length over their first 5 game days.
float lengthOf(const Fish& f) {
  static const float BASE[aquarium::NSPECIES] = {50, 50, 54, 58, 70};
  return BASE[f.species] * (0.55f + 0.45f * fminf(1, ageDays(f) / 5));
}
float baseSpeed(const Fish& f) { return 22 + (80 - lengthOf(f)) * 0.4f; }

// New fish swim in from a random side.
void placeFish(Fish& f) {
  f.dir = random(2) ? 1 : -1;
  f.x = f.dir > 0 ? -lengthOf(f) * 0.6f : W + lengthOf(f) * 0.6f;
  f.entering = true;
  f.y = f.targetY = frand(50, 160);
  f.face = f.dir;
  f.speed = baseSpeed(f);
  f.phase = frand(0, 6.28f);
  f.bob = frand(0, 6.28f);
  f.timer = frand(2, 5);
  f.notice = frand(1.0f, 2.5f);
  f.dieT = 0;
}

Fish* addFish(int species, const char* name) {
  if (nFish >= MAX_FISH) return nullptr;
  Fish& f = fish[nFish++];
  f = {};
  f.species = species;
  f.state = ALIVE;
  strncpy(f.name, name, aquarium::FISH_NAME_LEN);
  f.color = 0x00dcff;
  f.born = f.lastFed = gameSec;
  placeFish(f);
  autoStarter = true;
  saveSoon = true;
  return &f;
}

void removeAt(int i) {
  for (int k = i; k < nFish - 1; ++k) fish[k] = fish[k + 1];
  --nFish;
  saveSoon = true;
}

int starterCount() {
  int n = 0;
  for (int i = 0; i < nFish; ++i) n += fish[i].species == 0;
  return n;
}

// ---------- food ----------
struct Pellet { float x, y, age; bool alive; };
constexpr int NPELLET = 10;
constexpr float PELLET_LIFE = 30;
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
  float wob = p.y < GROUND_Y ? fsin(now * 4.0f + p.x) * 1.2f : 0;
  int x = (int)(p.x + wob), y = (int)p.y;
  uint16_t c = shade({230, 150, 60}, fade), d = shade({150, 80, 30}, fade);
  plot(x, y, c); plot(x + 1, y, c); plot(x, y + 1, d); plot(x + 1, y + 1, d);
}

inline float headX(const Fish& f) { return f.x + f.face * lengthOf(f) * 0.48f; }

// ---------- piranha ----------
struct Piranha {
  bool active = false;
  int target = -1;              // -1 = everyone alive
  float x, y, face, phase, gulp;
  int dir;
  bool leaving;
} pir;

struct Popup { float x, y, t; char text[8]; };
constexpr int NPOP = 4;
Popup popups[NPOP];

void popup(float x, float y, const char* text) {
  for (auto& p : popups)
    if (p.t <= 0) { p.x = x; p.y = y; p.t = 1.8f; strncpy(p.text, text, 7); p.text[7] = 0; return; }
}

// ---------- fish behaviour ----------
bool fishChase(Fish& f) {
  Pellet* best = nullptr;
  float bestD = 1e9f, hx = headX(f);
  for (auto& p : pellets)
    if (p.alive && p.age >= f.notice) {
      float d = fabsf(p.x - hx) + fabsf(p.y - f.y);
      if (d < bestD) { bestD = d; best = &p; }
    }
  if (!best) return false;
  float L = lengthOf(f);
  float ex = best->x - hx, ey = best->y - f.y, r = fmaxf(7.0f, L * 0.2f);
  float rel = (best->x - f.x) * f.dir;                   // along the swim direction, from the middle
  if (rel < -L * 0.1f) f.dir = -f.dir;                   // behind its middle: turn around
  // aim where falling food will be in a moment, or the fish trails behind it all the way down
  f.targetY = best->y < GROUND_Y ? fminf(GROUND_Y, best->y + 14.0f * 0.4f) : best->y;
  // slow down close to the food so the mouth does not overshoot
  f.speed = baseSpeed(f) * 1.7f * fminf(1, fmaxf(0.25f, (fabsf(ex) + fabsf(ey)) / 40));
  // gulp: near the mouth, or touching the front half of the body
  bool front = rel > -2 && rel < L * 0.55f && fabsf(ey) < fmaxf(5.0f, L * 0.2f);
  if ((ex * ex + ey * ey < r * r || front) && fabsf(f.face) > 0.5f) {
    best->alive = false;
    f.lastFed = gameSec;
    saveSoon = true;
  }
  f.timer = 1.0f;
  return true;
}

void fishUpdate(Fish& f, float dt) {
  const float L = lengthOf(f);
  if (f.state == DYING) {                 // belly up, sinking (dieT is counted in tick())
    f.y = fminf(GROUND_Y - 4, f.y + dt * 35);
    f.phase += dt;
    return;
  }
  if (f.state == SKELETON) return;
  const bool starving = hunger(f) >= STARVING;
  const float margin = L * 0.6f + 4;      // keeps the whole fish on screen
  if (f.entering) {                       // straight in until it is fully visible
    f.speed = baseSpeed(f) * 1.2f;
    f.x += f.dir * f.speed * dt;
    f.face = f.dir;
    f.phase += dt * (4.0f + f.speed * 0.12f);
    if (f.x > margin && f.x < W - margin) { f.entering = false; f.timer = frand(1, 3); }
    return;
  }
  bool chasing = fishChase(f);
  bool fleeing = false;
  if (pir.active && !chasing) {           // keep away from the piranha
    float dx = f.x - pir.x;
    if (fabsf(dx) < 90) {
      f.dir = dx > 0 ? 1 : -1;
      f.speed = baseSpeed(f) * 2.2f;
      f.targetY = pir.y < 120 ? 180 : 50;   // dodge up or down too
      fleeing = true;
    }
  }
  if (!chasing && !fleeing) f.timer -= dt;
  if (!chasing && !fleeing && f.timer <= 0) {   // new plan every few seconds
    f.timer = frand(3, 8);
    f.targetY = starving ? GROUND_Y - L * 0.22f - frand(0, 4) : frand(30, 170);
    f.speed = baseSpeed(f) * (starving ? 0.45f : frand(0.6f, 1.4f));
    if (random(100) < 30) f.dir = -f.dir;
  }
  if (starving && !chasing) f.targetY = fmaxf(f.targetY, GROUND_Y - L * 0.22f - 4);   // tired, near the ground
  if (f.dir > 0 && f.x > W - margin) f.dir = -1;
  if (f.dir < 0 && f.x < margin) f.dir = 1;
  float step = dt * 2.0f;                 // a turn takes about a second
  f.face = f.face < f.dir ? fminf(f.face + step, f.dir) : fmaxf(f.face - step, f.dir);
  f.x += f.face * f.speed * dt;
  f.x = fminf(fmaxf(f.x, margin * 0.8f), W - margin * 0.8f);   // cornered fish stay in view
  float vy = (f.targetY - f.y) * (chasing ? 4.0f : 0.5f);   // up/down: quick when food is near
  vy = fminf(fmaxf(vy, -60.0f), 60.0f);
  f.y += vy * fminf(dt, 0.25f);
  f.y = fminf(fmaxf(f.y, L * 0.25f), GROUND_Y - L * 0.15f);
  f.phase += dt * ((starving ? 2.0f : 4.0f) + f.speed * 0.12f);
}

void piranhaUpdate(float dt) {
  if (!pir.active) return;
  pir.phase += dt * 9;
  pir.gulp = fmaxf(0, pir.gulp - dt * 3);
  // pick the prey: the requested fish, or the nearest living one
  int prey = -1;
  float best = 1e9f;
  for (int i = 0; i < nFish && !pir.leaving; ++i) {
    if (fish[i].state != ALIVE || (pir.target >= 0 && i != pir.target)) continue;
    float d = fabsf(fish[i].x - pir.x) + fabsf(fish[i].y - pir.y);
    if (d < best) { best = d; prey = i; }
  }
  if (prey < 0) pir.leaving = true;
  float tx, ty;
  if (pir.leaving) { tx = pir.dir > 0 ? W + 80 : -80; ty = pir.y; }
  else { tx = fish[prey].x; ty = fish[prey].y; }
  int want = tx > pir.x ? 1 : -1;
  if (fabsf(tx - pir.x) > 20 || pir.leaving) pir.dir = want;
  float step = dt * 3.0f;
  pir.face = pir.face < pir.dir ? fminf(pir.face + step, pir.dir) : fmaxf(pir.face - step, pir.dir);
  pir.x += pir.face * (pir.leaving ? 70 : 95) * dt;
  pir.y += (ty - pir.y) * fminf(1, dt * 3);
  if (!pir.leaving && prey >= 0) {
    float hx = pir.x + pir.face * 34, hy = pir.y;
    float ex = fish[prey].x - hx, ey = fish[prey].y - hy;
    // chomp, but only where you can see it: the prey and the piranha's head fully on screen
    const float pm = lengthOf(fish[prey]) * 0.55f;
    bool visible = fish[prey].x > pm && fish[prey].x < W - pm && hx > 12 && hx < W - 12;
    if (visible && ex * ex + ey * ey < 20 * 20) {
      int v = value(fish[prey]);
      coins += v;
      char s[8];
      snprintf(s, sizeof s, "+%d", v);
      popup(fish[prey].x, fish[prey].y - 10, s);
      Serial.printf("[game] piranha ate %s at x=%.0f (+%d coins, now %ld)\r\n", fish[prey].name, fish[prey].x, v, (long)coins);
      removeAt(prey);
      if (pir.target >= 0) pir.leaving = true;   // only that one
      pir.gulp = 1;
    }
  }
  if (pir.leaving && (pir.x > W + 70 || pir.x < -70)) pir.active = false;
}

// ---------- drawing helpers ----------
// Thick line (capsule) of width w.
void seg(float x0, float y0, float x1, float y1, float w, Rgb c, float a = 1) {
  const float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, inv = l2 > 0 ? 1 / l2 : 0, r = w / 2 + 0.5f;
  for (int y = max(stripTop, (int)(fminf(y0, y1) - r)); y <= min(stripTop + STRIP_H - 1, (int)(fmaxf(y0, y1) + r)); ++y)
    for (int x = max(0, (int)(fminf(x0, x1) - r)); x <= min(W - 1, (int)(fmaxf(x0, x1) + r)); ++x) {
      float qx = x + 0.5f - x0, qy = y + 0.5f - y0, t = (qx * dx + qy * dy) * inv;
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      float ex = qx - t * dx, ey = qy - t * dy, d2 = ex * ex + ey * ey;
      if (d2 < r * r) blend(x, y, c, fminf(1, r - fsqrt(d2)) * a);
    }
}

// ---------- fish looks ----------
enum Pattern : uint8_t { PLAIN, CLOWN, ANGEL, BETTA, KOI, PIRANHA };
struct Look {
  float a, b, c;            // body half-length, half-height, center (fractions of the length)
  float tailLen, tailH;     // tail length (fraction), tail height (x body half-height)
  float dorsal, anal;       // fin heights (x body half-height), 0 = none
  bool fork, flowing;
  Pattern pattern;
  Rgb body, fin;
};
const Look LOOKS[] = {
  {0.36f, 0.22f, 0.12f, 0.32f, 1.05f, 0.55f, 0.00f, true, false, PLAIN, {0, 220, 255}, {0, 0, 0}},
  {0.36f, 0.24f, 0.12f, 0.24f, 0.95f, 0.45f, 0.25f, false, false, CLOWN, {255, 110, 0}, {255, 110, 0}},
  {0.27f, 0.30f, 0.12f, 0.20f, 0.80f, 1.70f, 1.70f, true, false, ANGEL, {225, 228, 238}, {230, 225, 160}},
  {0.30f, 0.17f, 0.16f, 0.48f, 2.40f, 1.10f, 1.10f, false, true, BETTA, {70, 80, 255}, {230, 40, 150}},
  {0.42f, 0.18f, 0.08f, 0.30f, 1.10f, 0.45f, 0.00f, true, true, KOI, {250, 246, 236}, {250, 200, 120}},
  {0.38f, 0.30f, 0.10f, 0.22f, 1.00f, 0.50f, 0.35f, true, false, PIRANHA, {95, 100, 118}, {80, 85, 100}},
};

inline Rgb mix(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

// Body color for a point (nx, ny in -1..1 of the body ellipse).
Rgb bodyColor(const Look& lk, Rgb base, float nx, float ny, float& k) {
  switch (lk.pattern) {
    case CLOWN: {
      static const float BANDS[3] = {0.5f, -0.05f, -0.62f};
      for (float c : BANDS) {
        float d = fabsf(nx - c);
        if (d < 0.11f) return {255, 255, 255};
        if (d < 0.16f) { k = 1; return {20, 20, 20}; }
      }
      return base;
    }
    case ANGEL: {
      static const float BARS[3] = {0.38f, -0.12f, -0.6f};
      for (float c : BARS) if (fabsf(nx - c) < 0.09f) { k = 1; return {35, 35, 70}; }
      return mix(base, {240, 230, 170}, fmaxf(0, -ny) * 0.4f);
    }
    case BETTA: return mix(base, lk.fin, (1 - nx) * 0.5f);
    case KOI: {
      float s = fsin(nx * 5.3f + 1.1f) * fsin(ny * 3.7f + 0.5f) + fsin(nx * 8.1f) * 0.4f;
      k *= 1 + 0.08f * fsin(now * 3 + nx * 6);                // golden shimmer
      return s > 0.3f ? Rgb{255, 90, 30} : (s > 0.15f ? Rgb{255, 180, 70} : base);
    }
    case PIRANHA: return ny > 0.15f ? Rgb{220, 40, 40} : base;
    default: return base;
  }
}

struct DrawFish {   // everything fishDraw needs, so fish and piranha share it
  float x, y, L, face, phase, bob;
  int species;      // index into LOOKS
  Rgb base;
  bool eyesClosed;
  float pale;       // 0 normal .. 1 grey (dying)
  bool bellyUp;
  float jaw;        // piranha mouth opening 0..1
};

void fishDraw(const DrawFish& f) {
  const Look& lk = LOOKS[f.species];
  const float L = f.L;
  const float a = L * lk.a, b = L * lk.b, bc = L * lk.c;
  const float tailBase = bc - a * 0.8f, tailLen = L * lk.tailLen, tailEnd = tailBase - tailLen;
  const float wag = fsin(f.phase) * b * 0.55f;
  const float eyeX = bc + a * 0.55f, eyeY = -b * 0.18f, eyeR = fmaxf(1.6f, b * 0.24f);
  const float cy = f.y + fsin(now * 1.3f + f.bob) * 2.0f;
  float fc = f.face;
  if (fabsf(fc) < 0.12f) fc = fc < 0 ? -0.12f : 0.12f;
  const float front = bc + a, back = tailEnd;
  const float finUp = b * fmaxf(1.5f, 0.9f + lk.dorsal), finDown = b * fmaxf(1.3f, 0.9f + lk.anal);
  const float tailHalf = b * lk.tailH * 1.1f + fabsf(wag);
  const float up = fmaxf(finUp, tailHalf), down = fmaxf(finDown, tailHalf);
  int xa = max(0, ffloor(f.x + fminf(front * fc, back * fc)) - 1);
  int xb = min(W - 1, -ffloor(-(f.x + fmaxf(front * fc, back * fc))) + 1);
  int ya = max(stripTop, ffloor(cy - (f.bellyUp ? down : up)) - 1);
  int yb = min(stripTop + STRIP_H - 1, -ffloor(-(cy + (f.bellyUp ? up : down))) + 1);
  if (ya > yb || xa > xb) return;
  const float turnDark = 0.55f + 0.45f * fabsf(f.face);
  const float invFc = 1.0f / fc, invA = 1.0f / a, invB = 1.0f / b;
  const float invFin = 1.0f / (a * 0.85f), invTail = 1.0f / tailLen;
  const Rgb grey = {150, 150, 150};
  auto out = [&](int sx, int sy, Rgb c, float k) {
    if (f.pale > 0) c = mix(c, grey, f.pale);
    plot(sx, sy, shade(c, k * turnDark));
  };
  const Rgb finBase = lk.pattern == PLAIN ? f.base : lk.fin;

  for (int sy = ya; sy <= yb; ++sy) {
    float ly = sy + 0.5f - cy;
    if (f.bellyUp) ly = -ly;
    for (int sx = xa; sx <= xb; ++sx) {
      const float lx = (sx + 0.5f - f.x) * invFc;
      // eye: open, or a closed line when starving
      float ex = lx - eyeX, ey = ly - eyeY;
      if (ex * ex + ey * ey <= eyeR * eyeR) {
        if (f.eyesClosed) {
          // closed: a thick lid line, curved down like a sleepy eye
          float lid = ey - eyeR * 0.2f + ex * ex / (eyeR * 1.6f);   // a smile-shaped line: ‿
          if (fabsf(lid) < 0.55f + eyeR * 0.15f && fabsf(ex) < eyeR * 0.95f) { out(sx, sy, {5, 5, 5}, 1); continue; }
        } else {
          float px = ex - eyeR * 0.25f;
          bool pupil = px * px + ey * ey <= eyeR * eyeR * 0.3f;
          Rgb e = lk.pattern == PIRANHA ? (pupil ? Rgb{0, 0, 0} : Rgb{255, 60, 40}) : (pupil ? Rgb{0, 0, 0} : Rgb{240, 240, 240});
          out(sx, sy, e, 1);
          continue;
        }
      }
      // body
      float nx = (lx - bc) * invA, ny = ly * invB;
      float d = nx * nx + ny * ny;
      if (d <= 1.0f) {
        // piranha teeth and jaw
        if (lk.pattern == PIRANHA && nx > 0.55f) {
          float mouthY = b * 0.22f, gap = f.jaw * b * 0.35f;
          if (fabsf(ly - mouthY) < gap) continue;                       // open mouth
          if (fabsf(ly - mouthY) < gap + b * 0.16f && ((int)(lx * 0.8f) & 1)) { out(sx, sy, {255, 255, 255}, 1); continue; }
        }
        float k = 1.05f + 0.25f * ny;                                   // lighter belly, darker back
        Rgb c = bodyColor(lk, f.base, nx, ny, k);
        if (lk.pattern != CLOWN && lk.pattern != PIRANHA && fabsf(lx - (bc + a * 0.3f)) < 0.9f && d < 0.8f) k *= 0.6f;   // gill line
        if (d > 0.85f) k *= 0.8f;                                       // outline
        out(sx, sy, c, k);
        continue;
      }
      // dorsal and anal fins
      if (lx > bc - a * 0.6f && lx < bc + a * 0.25f) {
        float v = (lx - (bc - a * 0.6f)) * invFin;                      // 0 back .. 1 front
        float sweep = (1.0f - v);
        if (ly < 0 && ly >= -b * (0.9f + lk.dorsal * sweep * (lk.flowing ? 1 + 0.12f * fsin(now * 5 + lx * 0.3f) : 1))) {
          out(sx, sy, mix(finBase, {255, 255, 255}, lk.pattern == ANGEL ? 0.2f : 0), 0.62f);
          continue;
        }
        if (lk.anal > 0 && ly > 0 && v < 0.85f && ly <= b * (0.9f + lk.anal * sweep)) {
          out(sx, sy, finBase, 0.6f);
          continue;
        }
      }
      // tail: widens backward, swings with the wag; forked, or a flowing fan
      if (lx <= tailBase && lx >= tailEnd) {
        float u = (tailBase - lx) * invTail;                            // 0 base .. 1 end
        float c = wag * u * u;
        float hh = b * (0.2f + (lk.tailH - 0.2f) * u);
        if (lk.flowing) hh *= 1 + 0.12f * fsin(u * 7 + now * 6);
        float dy = fabsf(ly - c);
        if (dy <= hh && !(lk.fork && u > 0.75f && dy < (u - 0.75f) * b * 2.4f)) {
          float k = (0.75f - 0.2f * u);
          if (lk.flowing) k *= 0.85f + 0.15f * fsin(dy * 1.4f);          // fin rays
          out(sx, sy, finBase, k);
        }
      }
    }
  }
}

void skeletonDraw(const Fish& f) {
  const float L = lengthOf(f), y = GROUND_Y - 3, x = f.x, s = f.face >= 0 ? 1 : -1;
  if (y - L * 0.25f > stripTop + STRIP_H || y + L * 0.1f < stripTop) return;
  const Rgb bone = {225, 220, 200};
  seg(x - s * L * 0.42f, y, x + s * L * 0.2f, y, 1.6f, bone);                 // spine
  for (int i = 0; i < 5; ++i) {                                                  // ribs
    float rx = x + s * (L * 0.14f - i * L * 0.09f), h = L * (0.17f - i * 0.02f);
    seg(rx, y, rx - s * 2, y - h, 1.2f, bone);
    seg(rx, y, rx - s * 2, y + h * 0.5f, 1.2f, bone, 0.8f);
  }
  float hx = x + s * L * 0.3f, hr = L * 0.11f;                                  // skull
  for (int py = max(stripTop, (int)(y - hr - 2)); py <= min(stripTop + STRIP_H - 1, (int)(y + hr + 2)); ++py)
    for (int px = (int)(hx - hr - 2); px <= (int)(hx + hr + 2); ++px) {
      float dx = px + 0.5f - hx, dy = py + 0.5f - y, d2 = dx * dx + dy * dy;
      float ex = dx - s * hr * 0.3f, ey = dy + hr * 0.2f;
      if (ex * ex + ey * ey < hr * hr * 0.12f) continue;                         // eye socket
      if (d2 < hr * hr) blend(px, py, bone, 1);
    }
  float tx = x - s * L * 0.42f;                                                  // tail bones
  seg(tx, y, tx - s * L * 0.14f, y - L * 0.12f, 1.3f, bone);
  seg(tx, y, tx - s * L * 0.14f, y + L * 0.1f, 1.3f, bone);
}

// ---------- seaweed (grows every game day) ----------
struct Weed { float x, base, phase, width; Rgb color; };
Weed weeds[] = {
  {22, 70, 0.0f, 4.0f, {20, 160, 60}},
  {40, 50, 1.7f, 3.0f, {40, 200, 80}},
  {120, 40, 3.1f, 3.0f, {30, 180, 70}},
  {190, 80, 4.4f, 4.5f, {20, 150, 50}},
  {214, 55, 2.2f, 3.5f, {60, 210, 90}},
};
constexpr float GROW_PER_DAY = 30, WEED_MAX = 222;

float weedHeight(const Weed& w) {
  float days = (float)((gameSec - trimmedAt) / DAY_SECONDS);
  return fminf(WEED_MAX, w.base + GROW_PER_DAY * days * (0.8f + 0.4f * (w.width / 4.5f)));
}

void weedDraw(const Weed& w) {
  float height = weedHeight(w);
  int top = H - (int)height;
  for (int y = max(top, stripTop); y < min(H, stripTop + STRIP_H); ++y) {
    float t = (H - y) / height;                                   // 0 base .. 1 tip
    float sway = fsin(now * 1.1f + w.phase + t * 2.6f) * 14.0f * t * fminf(1.3f, height / 110)
               + fsin(now * 2.3f + w.phase * 2.0f + t * 5.0f) * 2.0f * t;
    float hw = w.width * (1.0f - 0.75f * t);
    float cx = w.x + sway;
    span(y, (int)(cx - hw), (int)(cx + hw), shade(w.color, 0.55f + 0.6f * t));
    plot((int)cx, y, shade(w.color, 0.35f + 0.4f * t));         // a darker vein down the middle
  }
}

// Cut-off leaf pieces drifting up after a trim.
struct Flake { float x, y, age; Rgb c; };
constexpr int NFLAKE = 16;
Flake flakes[NFLAKE];

// ---------- ground and bubbles ----------
void groundDraw() {
  for (int y = max(H - 5, stripTop); y < min(H, stripTop + STRIP_H); ++y)
    for (int x = 0; x < W; ++x) {
      uint32_t h = (x * 374761393u + y * 668265263u) ^ 0x5bd1e995;   // fixed speckle
      h = (h ^ (h >> 13)) * 1274126177u;
      float k = 0.25f + 0.25f * ((h >> 24) / 255.0f) - 0.04f * (H - 1 - y);
      plot(x, y, shade({200, 160, 100}, k));
    }
}

struct Bubble { float x0, y, r, speed, phase; };
constexpr int NBUB = 12;
Bubble bubbles[NBUB];

void bubbleSpawn(Bubble& b, bool anywhere) {
  b.x0 = random(100) < 60 ? frand(150, 160) : frand(10, W - 10);   // mostly one stream at the right
  b.r = frand(1.5f, 4.0f);
  b.y = anywhere ? frand(0, H) : H + b.r;
  b.speed = frand(18, 40) + b.r * 4;
  b.phase = frand(0, 6.28f);
}

void bubbleDraw(const Bubble& b) {
  float bx = b.x0 + fsin(now * 3.0f + b.phase) * 2.5f;
  int ya = max((int)(b.y - b.r) - 1, stripTop), yb = min((int)(b.y + b.r) + 1, stripTop + STRIP_H - 1);
  for (int y = ya; y <= yb; ++y)
    for (int x = (int)(bx - b.r) - 1; x <= (int)(bx + b.r) + 1; ++x) {
      float dx = x + 0.5f - bx, dy = y + 0.5f - b.y, d = fsqrt(dx * dx + dy * dy);
      if (d > b.r) continue;
      if (d > b.r - 1.2f) plot(x, y, rgb(140, 200, 255));               // rim
      else if (dx < 0 && dy < 0 && d < b.r * 0.6f && d > b.r * 0.2f) plot(x, y, rgb(230, 245, 255));
    }
}

// ---------- saving ----------
struct SavedFish { uint8_t species, state; char name[aquarium::FISH_NAME_LEN + 1]; uint32_t color; double born, lastFed; float x; };
struct SavedGame { uint16_t version; uint8_t n, autoStarter; double game; int32_t coins; double trimmedAt; SavedFish fish[MAX_FISH]; };
constexpr uint16_t SAVE_VERSION = 1;

void save() {
  SavedGame g = {};
  g.version = SAVE_VERSION;
  g.n = nFish;
  g.autoStarter = autoStarter;
  g.game = gameSec;
  g.coins = coins;
  g.trimmedAt = trimmedAt;
  for (int i = 0; i < nFish; ++i) {
    const Fish& f = fish[i];
    SavedFish& o = g.fish[i];
    o.species = f.species;
    o.state = f.state == DYING ? SKELETON : f.state;
    memcpy(o.name, f.name, sizeof f.name);
    o.color = f.color;
    o.born = f.born;
    o.lastFed = f.lastFed;
    o.x = f.x;
  }
  persist::save("game", &g, sizeof g);
  sinceSave = 0;
  saveSoon = false;
}

void load() {
  SavedGame g;
  if (!persist::load("game", &g, sizeof g) || g.version != SAVE_VERSION) {
    Serial.println("[game] new game");
    addFish(0, "Fred");
    return;
  }
  gameSec = g.game;
  coins = g.coins;
  trimmedAt = g.trimmedAt;
  nFish = 0;
  autoStarter = g.autoStarter;
  for (int i = 0; i < g.n && i < MAX_FISH; ++i) {
    Fish& f = fish[nFish++];
    f = {};
    f.species = g.fish[i].species < aquarium::NSPECIES ? g.fish[i].species : 0;
    f.state = (FishState)g.fish[i].state;
    memcpy(f.name, g.fish[i].name, sizeof f.name);
    f.name[aquarium::FISH_NAME_LEN] = 0;
    f.color = g.fish[i].color;
    f.born = g.fish[i].born;
    f.lastFed = g.fish[i].lastFed;
    placeFish(f);
    if (f.state == SKELETON) { f.x = g.fish[i].x; f.entering = false; }
  }
  Serial.printf("[game] loaded: day %.2f, %ld coins, %d fish\r\n", gameSec / DAY_SECONDS, (long)coins, nFish);
}
}  // namespace

namespace aquarium {

void begin() {
  for (auto& b : bubbles) bubbleSpawn(b, true);
  load();
}

void tick(float dt) {
  gameSec += dt;
  sinceSave += dt;
  for (int i = 0; i < nFish; ++i) {
    Fish& f = fish[i];
    if (f.state == ALIVE && hunger(f) >= 1.0f) {
      f.state = DYING;
      f.dieT = 0;
      saveSoon = true;
      Serial.printf("[game] %s starved\r\n", f.name);
    }
    if (f.state == DYING) {
      f.dieT += dt;
      if (f.dieT > 4.5f) { f.state = SKELETON; saveSoon = true; }
    }
  }
  if (nFish == 0 && !pir.active && autoStarter) {        // empty tank: a new starter fish arrives
    if (respawnIn < 0) respawnIn = 4;
    respawnIn -= dt;
    if (respawnIn <= 0) { respawnIn = -1; addFish(0, "Fred"); }
  }
  if ((saveSoon && sinceSave > 3) || sinceSave > 300) save();   // at most 5 min of game time lost on power-off
}

void update(float dt) {
  now += dt;
  pelletsUpdate(dt);
  for (int i = 0; i < nFish; ++i) {
    fishUpdate(fish[i], dt);
  }
  piranhaUpdate(dt);
  for (auto& b : bubbles) {
    b.y -= b.speed * dt;
    if (b.y < -b.r - 2) bubbleSpawn(b, false);
  }
  for (auto& f : flakes)
    if (f.age > 0) { f.age -= dt; f.y -= dt * 12; f.x += fsin(now * 2 + f.y * 0.1f) * dt * 8; }
  for (auto& p : popups)
    if (p.t > 0) { p.t -= dt; p.y -= dt * 14; }
}

void draw() {
  for (auto& w : weeds) weedDraw(w);
  groundDraw();
  for (auto& p : pellets) pelletDraw(p);
  for (int i = 0; i < nFish; ++i) if (fish[i].state == SKELETON) skeletonDraw(fish[i]);
  for (int i = 0; i < nFish; ++i) {
    const Fish& f = fish[i];
    if (f.state == SKELETON) continue;
    DrawFish d = {f.x, f.y, lengthOf(f), f.face, f.phase, f.bob, f.species,
                  f.species == 0 ? hexRgb(f.color) : LOOKS[f.species].body,
                  f.state == ALIVE && hunger(f) >= STARVING, 0, false, 0};
    if (f.state == DYING) {                                   // grey, belly up, then fading into bones
      d.pale = fminf(1, f.dieT / 2.0f + 0.4f);
      d.bellyUp = true;
      d.eyesClosed = true;
    } else if (d.eyesClosed) {
      d.pale = 0.3f;
    }
    fishDraw(d);
  }
  if (pir.active) {
    DrawFish p = {pir.x, pir.y, 84, pir.face, pir.phase, 0, PIRANHA, LOOKS[PIRANHA].body, false, 0, false,
                  0.3f + 0.7f * pir.gulp + 0.2f * fsin(pir.phase * 0.5f)};
    fishDraw(p);
  }
  for (auto& f : flakes)
    if (f.age > 0) {
      float a = fminf(1, f.age / 2);
      blend((int)f.x, (int)f.y, f.c, a); blend((int)f.x + 1, (int)f.y, f.c, a);
      blend((int)f.x, (int)f.y + 1, f.c, a * 0.7f);
    }
  for (auto& b : bubbles) bubbleDraw(b);
  for (auto& p : popups)
    if (p.t > 0) textCentered((int)p.x, (int)p.y, p.text, 0.7f, {255, 210, 60}, fminf(1, p.t));
}

int feed(int n) {
  int dropped = 0;
  for (auto& p : pellets)
    if (!p.alive && dropped < n) { p = {frand(40, W - 40), frand(-12, 0), 0, true}; ++dropped; }
  return dropped;
}

void trim() {
  int k = 0;
  for (auto& w : weeds) {                                       // leaf pieces from the cut tips
    float h = weedHeight(w);
    if (h - w.base < 6) continue;
    for (int j = 0; j < 3 && k < NFLAKE; ++j, ++k)
      flakes[k] = {w.x + frand(-8, 8), H - frand(w.base, h), frand(2.5f, 4.5f), w.color};
  }
  trimmedAt = gameSec;
  saveSoon = true;
}

void startle() {
  for (int i = 0; i < nFish; ++i) {
    Fish& f = fish[i];
    if (f.state != ALIVE) continue;
    f.dir = random(2) ? 1 : -1;
    f.speed = baseSpeed(f) * 3.0f;
    f.timer = 0.8f;
  }
}

String buy(const char* key) {
  int s = -1;
  for (int i = 1; i < NSPECIES; ++i) if (!strcmp(key, SPECIES[i].key)) s = i;
  if (s < 0) return "err buy: clown, angel, betta or koi";
  if (nFish >= MAX_FISH) return "err buy: the tank is full (3 fish)";
  if (coins < SPECIES[s].price) return "err buy: needs " + String(SPECIES[s].price) + " coins";
  coins -= SPECIES[s].price;
  addFish(s, SPECIES[s].name);
  save();
  return String("ok bought ") + SPECIES[s].name;
}

String removeFish(int i) {
  if (i < 0 || i >= nFish) return "err remove: no such fish";
  if (pir.active) return "err remove: wait for the piranha";
  String n = fish[i].name;
  removeAt(i);
  if (nFish == 0) autoStarter = false;   // the user makes room on purpose: no free fish pops up
  save();
  return "ok removed " + n;
}

String piranha(int target) {
  if (pir.active) return "err piranha: already hunting";
  if (target >= nFish) return "err piranha: no such fish";
  if (target >= 0 && fish[target].state != ALIVE) return "err piranha: that fish is not alive";
  bool any = false;
  for (int i = 0; i < nFish; ++i) any |= fish[i].state == ALIVE;
  if (!any) return "err piranha: no living fish";
  pir = {};
  pir.active = true;
  pir.target = target;
  pir.dir = random(2) ? 1 : -1;
  pir.x = pir.dir > 0 ? -70 : W + 70;
  pir.y = frand(60, 150);
  pir.face = pir.dir;
  return target < 0 ? "ok piranha: eat all" : "ok piranha: eat " + String(fish[target].name);
}

String addStarter() {
  if (starterCount()) return "err starter: only one starter fish at a time";
  if (nFish >= MAX_FISH) return "err starter: the tank is full (3 fish)";
  addFish(0, "Fred");
  save();
  return "ok starter fish added";
}

String rename(int i, const char* name) {
  if (i < 0 || i >= nFish) return "err name: no such fish";
  strncpy(fish[i].name, name, FISH_NAME_LEN);
  fish[i].name[FISH_NAME_LEN] = 0;
  saveSoon = true;
  return "ok name " + String(i);
}

String recolor(int i, uint32_t rgb) {
  if (i < 0 || i >= nFish) return "err color: no such fish";
  if (fish[i].species != 0) return "err color: only the starter fish can be recolored";
  fish[i].color = rgb;
  saveSoon = true;
  return "ok color " + String(i);
}

String advance(float hours) {
  tick(hours * 3600);
  return "ok game day " + String(gameSec / DAY_SECONDS, 2);
}

String json() {
  String s = "{\"coins\":" + String(coins) + ",\"day\":" + String(gameSec / DAY_SECONDS, 2) +
             ",\"plants\":" + String((gameSec - trimmedAt) / DAY_SECONDS, 1) +
             ",\"pir\":" + (pir.active ? "true" : "false") + ",\"fish\":[";
  for (int i = 0; i < nFish; ++i) {
    const Fish& f = fish[i];
    const char* st = f.state != ALIVE ? "dead" : hunger(f) >= STARVING ? "starving" : "ok";
    char col[7];
    snprintf(col, sizeof col, "%06x", (unsigned)f.color);
    String name;
    for (const char* c = f.name; *c; ++c) if (*c != '"' && *c != '\\') name += *c;
    if (i) s += ',';
    s += "{\"n\":\"" + name + "\",\"s\":\"" + SPECIES[f.species].key + "\",\"st\":\"" + st +
         "\",\"age\":" + String(ageDays(f), 1) + ",\"val\":" + String(f.state == ALIVE ? value(f) : 0) +
         ",\"hun\":" + String(f.state == ALIVE ? fminf(1, hunger(f)) : 1, 2) + ",\"c\":\"" + col + "\"}";
  }
  return s + "]}";
}

void saveNow() { save(); }

}  // namespace aquarium
