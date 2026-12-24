// Graphics code: allow the FPU's fast reciprocal/sqrt instructions instead of exact library calls.
#pragma GCC optimize("fast-math")
#include "scene.h"
#include "gfx.h"
#include "clockface.h"
#include "aquarium.h"
#include <math.h>

namespace {
using namespace gfx;

float now = 0;   // scene time in seconds

inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }

// ---------- dog toys and food ----------
// Chicken wings fall from the top, land on the lawn and get eaten in a few bites.
struct Wing { float x, y, vy, left; bool alive; float tilt, flip; };   // flip: -1 = bone points left
constexpr int NWING = 3;
Wing wings[NWING];

// A ball thrown in from the side: flies, bounces off the grass and the glass, rolls out.
struct Ball { float x, y, vx, vy, spin; bool active, held; } ball;
constexpr float BALL_R = 6;

// Dirt kicked up while the dog digs.
struct Dirt { float x, y, vx, vy, t; };
constexpr int NDIRT = 24;
Dirt dirt[NDIRT];

// The hole the dog digs to leave; it closes again afterwards.
struct Hole { float x, w, closing; bool active; } hole;

// ---------- dog: a white Shih Tzu in the garden ----------
// It never turns around on screen. It walks off one side and later comes back from a random side,
// now and then drops in from the top, or digs a hole and disappears into it.
// Local coordinates (before scaling): lx forward (head at +), ly up is negative, 0 = floor.
enum DogState { WALK, STAND, SIT, EAT, HOP, DIG, SINK, AWAY, DROP };
struct Dog {
  float x = 120, face = 1, scale = 1.3f;
  int dir = 1;
  DogState state = STAND;
  float stateTime = 2, targetX = 120, speed = 28;
  float gait = 0, wag = 0, wagSpeed = 6, sit = 0, hop = 0, hopT = 0, eat = 0, blink = 0, nextBlink = 3;
  float sink = 0, vy = 0, dig = 0;
  bool tongue = false, carrying = false;
  Wing* meal = nullptr;
} dog;

constexpr float DOG_FLOOR = H - 9;   // paws on the grass
constexpr float DOG_HEAD_X = 26;     // head center, local
constexpr float DOG_OFF = 64;        // this far past the edge, the dog is out of sight

inline float dogHeadScreenX() { return dog.x + dog.dir * DOG_HEAD_X * dog.scale; }
inline float dogMouthX() { return dog.x + dog.dir * (DOG_HEAD_X + 9) * dog.scale; }
inline bool dogVisible() { return dog.state != AWAY; }
inline bool dogOnGround() { return dog.state != AWAY && dog.state != DROP && dog.state != SINK; }

void dogSet(DogState s, float t) { dog.state = s; dog.stateTime = t; }

// Next place to stop: anywhere in the space still ahead, or walk off when there is little room left.
float nextStop() {
  constexpr float MARGIN = 38;
  const float x = dog.x, far = dog.dir > 0 ? W - MARGIN : MARGIN;
  const float room = (far - x) * dog.dir;
  if (room < 25 || random(100) < 20) return dog.dir > 0 ? W + DOG_OFF + 2 : -DOG_OFF - 2;
  // on screen: anywhere ahead; just coming in: anywhere across the screen
  const float near = x < 0 || x > W ? (dog.dir > 0 ? MARGIN : W - MARGIN) : x + dog.dir * 20;
  float a = fminf(near, far), b = fmaxf(near, far);
  return frand(a, b);
}

void dogWalkTo(float x, float speed) {
  dog.targetX = x;
  dog.speed = speed;
  dogSet(WALK, 30);
}
// Out of sight on the side it faces.
float exitX() { return dog.dir > 0 ? W + DOG_OFF + 2 : -DOG_OFF - 2; }

void dogHop() {
  if (!dogOnGround() || dog.state == HOP || dog.state == DIG) return;
  dog.hopT = 0;
  dog.tongue = true;
  dogSet(HOP, 1);
}

// Something it wants on the ground: food first, then the ball. Returns the point for the mouth.
bool dogGoal(float& gx, Wing*& wing) {
  wing = nullptr;
  float best = 1e9f;
  for (auto& w : wings)
    if (w.alive && w.y > DOG_FLOOR - 40) {
      float d = fabsf(w.x - dogHeadScreenX());
      if (d < best) { best = d; wing = &w; }
    }
  if (wing) { gx = wing->x; return true; }
  if (ball.active && !ball.held && !dog.carrying && ball.y > DOG_FLOOR - 50) { gx = ball.x; return true; }
  return false;
}

void dogComeBack() {
  Dog& d = dog;
  d.carrying = false;
  ball.held = false;
  d.sink = 0;
  d.meal = nullptr;
  if (random(100) < 7) {            // rarely: drop in from the top
    d.dir = random(2) ? 1 : -1;
    d.x = frand(60, W - 60);
    d.hop = DOG_FLOOR + 10;         // fully above the screen
    d.vy = 0;
    dogSet(DROP, 5);
    Serial.println("[dog] drops in from the top");
    return;
  }
  d.dir = random(2) ? 1 : -1;       // from a random side
  d.x = d.dir > 0 ? -DOG_OFF : W + DOG_OFF;
  d.hop = 0;
  dogWalkTo(nextStop(), 30);
}

void dirtKick(float dt) {
  static float acc = 0;
  acc += dt * 30;
  for (auto& p : dirt) {
    if (acc < 1) break;
    if (p.t > 0) continue;
    p = {hole.x + frand(-6, 6), DOG_FLOOR - 1, -dog.dir * frand(30, 90), -frand(60, 140), frand(0.8f, 1.4f)};
    acc -= 1;
  }
}

void dogUpdate(float dt) {
  Dog& d = dog;
  d.stateTime -= dt;
  d.wag += dt * d.wagSpeed;
  d.blink -= dt;
  d.nextBlink -= dt;
  if (d.nextBlink <= 0) { d.blink = 0.15f; d.nextBlink = frand(2.5f, 6); }
  d.face = d.dir;                   // never turns on screen

  // food or a ball on the ground: go there if it is ahead, or run off and come back from a side
  if (d.state == WALK || d.state == STAND || d.state == SIT) {
    float gx;
    Wing* w;
    if (dogGoal(gx, w)) {
      float ahead = (gx - dogMouthX()) * d.dir;
      float sp = w ? 48 : 70;
      if (ahead > -4) {
        float tx = gx - d.dir * (DOG_HEAD_X + 9) * d.scale;
        if (d.state != WALK || fabsf(d.targetX - tx) > 2) dogWalkTo(tx, sp);
      } else if (d.state != WALK || d.targetX != exitX()) {
        dogWalkTo(exitX(), sp + 15);   // behind it: around the long way
      }
      d.meal = w;
    } else {
      d.meal = nullptr;
    }
  }

  switch (d.state) {
    case WALK: {
      float left = (d.targetX - d.x) * d.dir;
      if (left <= 0.5f) {
        d.x = d.targetX;
        if (d.x > W + DOG_OFF || d.x < -DOG_OFF) {                        // gone
          if (d.carrying) { ball.active = ball.held = false; d.carrying = false; }
          dogSet(AWAY, frand(1.5f, 6));
          break;
        }
        if (d.meal && d.meal->alive && fabsf(d.meal->x - dogMouthX()) < 10) { dogSet(EAT, 3.2f); break; }
        if (ball.active && !ball.held && !d.carrying && fabsf(ball.x - dogMouthX()) < 10 && ball.y > DOG_FLOOR - 20) {
          ball.held = true;                                               // got it!
          d.carrying = true;
          d.tongue = false;
          dogHop();
          break;
        }
        if (d.carrying) { dogWalkTo(exitX(), 40); break; }                // proudly off with the ball
        int r = random(100);
        if (r < 6 && d.x > 50 && d.x < W - 50) {                          // rarely: dig a hole and leave
          hole = {d.x + d.dir * 8, 0, 0, true};
          dogSet(DIG, 3.0f);
          Serial.println("[dog] digs a hole");
        } else if (r < 40) dogSet(SIT, frand(3, 7));
        else dogSet(STAND, frand(1.5f, 4));
      } else {
        d.x += d.dir * d.speed * dt * fminf(1.0f, left / 6 + 0.3f);
        d.gait += dt * d.speed * 0.35f;
      }
      d.wagSpeed = d.meal || ball.active ? 14 : 7;
      break;
    }
    case EAT:
      d.eat = fminf(1, d.eat + dt * 5);
      d.wagSpeed = 16;
      if (d.meal && d.meal->alive) {
        // four bites, with chewing in between
        float bites = ffloor((3.2f - d.stateTime) / 0.7f) + 1;
        d.meal->left = fmaxf(0, 1 - bites * 0.25f);
        if (d.stateTime <= 0.3f) d.meal->alive = false;
      }
      if (d.stateTime <= 0) { d.meal = nullptr; d.tongue = true; dogHop(); }
      break;
    case HOP:
      d.hopT += dt;
      d.hop = fsin(fminf(d.hopT / 0.45f, 1.0f) * 3.14159f) * 18;
      d.wagSpeed = 18;
      if (d.hopT >= 0.45f) {
        d.hop = 0;
        if (d.carrying) dogWalkTo(exitX(), 40);
        else dogSet(STAND, 1.5f);
      }
      break;
    case DIG:
      d.dig += dt * 14;
      d.eat = fminf(0.7f, d.eat + dt * 3);   // head down
      d.wagSpeed = 12;
      hole.w = fminf(64, hole.w + dt * 30);
      dirtKick(dt);
      if (d.stateTime <= 0) { dogSet(SINK, 3); d.vy = 0; }
      break;
    case SINK:
      d.vy += dt * 120;
      d.sink += d.vy * dt;
      d.wagSpeed = 20;
      if (d.sink > 110) { hole.closing = 1; dogSet(AWAY, frand(3, 8)); }
      break;
    case DROP:
      d.vy += dt * 500;
      d.hop -= d.vy * dt;
      d.wagSpeed = 20;
      if (d.hop <= 0) { d.hop = 0; d.tongue = true; dogSet(STAND, 0.1f); dogHop(); }
      break;
    case AWAY:
      if (d.stateTime <= 0 && !hole.active) dogComeBack();
      break;
    case SIT:
    case STAND:
      d.wagSpeed = d.state == SIT ? 4 : 7;
      if (d.stateTime <= 0) {
        d.tongue = random(100) < 35;
        dogWalkTo(nextStop(), frand(24, 34));
      }
      break;
  }
  if (d.state != EAT && d.state != DIG) d.eat = fmaxf(0, d.eat - dt * 4);
  d.sit += ((d.state == SIT ? 1.0f : 0.0f) - d.sit) * fminf(1, dt * 4);

  // the hole closes up once the dog is gone
  if (hole.active && hole.closing > 0) {
    hole.closing -= dt * 0.4f;
    hole.w = 64 * fmaxf(0, hole.closing);
    if (hole.closing <= 0) hole.active = false;
  }
  for (auto& p : dirt)
    if (p.t > 0) {
      p.t -= dt;
      p.vy += dt * 400;
      p.x += p.vx * dt;
      p.y += p.vy * dt;
      if (p.y > DOG_FLOOR + 2) p.t = 0;
    }
}

void wingsUpdate(float dt) {
  for (auto& w : wings) {
    if (!w.alive) continue;
    if (w.y < DOG_FLOOR - 2) {
      w.vy += dt * 400;
      w.y = fminf(DOG_FLOOR - 2, w.y + w.vy * dt);
      if (w.y >= DOG_FLOOR - 2) {
        if (w.vy > 120) { w.vy = -w.vy * 0.3f; w.y = DOG_FLOOR - 2.1f; } else w.vy = 0;   // a small bounce
      }
    }
  }
}

void ballUpdate(float dt) {
  Ball& b = ball;
  if (!b.active) return;
  if (b.held) {                       // in the dog's mouth
    if (!dogVisible() || !dog.carrying) { b.active = b.held = false; return; }
    const float s = dog.scale;
    float headY = -46 - 4 * dog.sit + 12 * dog.eat;
    b.x = dog.x + dog.dir * (DOG_HEAD_X + 11) * s;
    b.y = DOG_FLOOR - dog.hop + dog.sink + (headY + 10) * s;
    return;
  }
  const float floorY = DOG_FLOOR - BALL_R + 1;
  b.vy += dt * 420;
  b.x += b.vx * dt;
  b.y += b.vy * dt;
  b.spin += b.vx * dt / BALL_R;
  if (b.y > floorY) {
    b.y = floorY;
    if (fabsf(b.vy) > 40) b.vy = -b.vy * 0.6f; else b.vy = 0;
    b.vx *= 1 - fminf(1, dt * 0.9f);  // grass slows it down
  }
  if (b.x < BALL_R && b.vx < 0) { b.x = BALL_R; b.vx = -b.vx * 0.6f; }       // bounces off the glass
  if (b.x > W - BALL_R && b.vx > 0) { b.x = W - BALL_R; b.vx = -b.vx * 0.6f; }
}

// Thrown from the side behind the dog, so it lands in front of it.
void throwBall() {
  Ball& b = ball;
  if (b.held) return;
  int from = dogVisible() ? -dog.dir : (random(2) ? 1 : -1);   // -1 = from the left
  b = {};
  b.active = true;
  b.x = from < 0 ? 2 : W - 2;
  b.y = frand(70, 120);
  b.vx = -from * frand(120, 190);
  b.vy = -frand(80, 160);
}

void dropWing() {
  for (auto& w : wings)
    if (!w.alive) {
      float x = frand(30, W - 30);
      if (dogOnGround()) {             // in front of the dog if there is room
        float ahead = dog.x + dog.dir * frand(75, 120);
        if (ahead > 20 && ahead < W - 20) x = ahead;
      }
      // the meat faces the dog, the bone points away; it keeps that direction
      float fl = dogOnGround() ? (dog.x > x ? -1.0f : 1.0f) : (random(2) ? 1.0f : -1.0f);
      w = {x, -12, 0, 1, true, frand(-0.25f, 0.25f), fl};
      return;
    }
}

// ---------- drawing the toys ----------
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

// A fried chicken wing: crispy golden meat and a bone sticking out. Bites take the meat away.
void wingDraw(const Wing& w) {
  constexpr float S = 1.9f;                                   // overall size
  if (!w.alive || w.y + 12 * S < stripTop || w.y - 12 * S > stripTop + STRIP_H) return;
  const float fl = w.flip;
  const float ct = fcos(w.tilt), st = fsin(w.tilt) * fl;
  const float meat = 0.25f + 0.75f * w.left;                  // what is left of the meat
  const float ma = 9 * S * meat, mb = 5.5f * S, mcx = (3 - 9 * (1 - meat)) * S;
  const float cy = w.y - mb * 0.6f;                           // resting on the grass
  // bone: from the meat to a knobbly end on the right
  float r0 = mcx + ma * 0.6f, r1 = 12 * S;
  float bx0 = w.x + fl * r0 * ct, by0 = cy + r0 * st, bx1 = w.x + fl * r1 * ct, by1 = cy + r1 * st;
  seg(bx0, by0, bx1, by1, 2.6f * S, {240, 232, 210});
  seg(bx1 - fl * st * 1.7f * S, by1 + ct * 1.7f * S, bx1 + fl * st * 1.7f * S, by1 - ct * 1.7f * S, 3.2f * S, {250, 244, 225});
  for (int y = max(stripTop, (int)(cy - 8 * S)); y <= min(stripTop + STRIP_H - 1, (int)(cy + 8 * S)); ++y)
    for (int x = max(0, (int)(w.x - 12 * S)); x <= min(W - 1, (int)(w.x + 12 * S)); ++x) {
      float px = (x + 0.5f - w.x) * fl, py = y + 0.5f - cy;
      float lx = px * ct + py * st - mcx, ly = -px * st + py * ct;
      float nx = lx / ma, ny = ly / mb, d = nx * nx + ny * ny;
      float bulge = 1 + 0.25f * (-nx);                        // a drumette: thicker toward the left
      if (d * (1 / (bulge * bulge)) > 1) continue;
      uint32_t h = hash32((uint32_t)(x * 31 + y * 977) ^ (uint32_t)(w.x * 13));
      float k = 1.05f - 0.35f * ny - (d > 0.8f ? 0.25f : 0) + ((h & 7) == 0 ? -0.25f : (h & 7) == 1 ? 0.18f : 0);
      Rgb c = (h >> 8 & 3) == 0 ? Rgb{235, 150, 50} : Rgb{205, 115, 35};   // crispy specks
      if (w.left < 1 && nx > 0.72f) c = {245, 215, 190};                   // bitten edge: white meat
      plot(x, y, shade(c, k));
    }
}

void ballDraw() {
  const Ball& b = ball;
  if (!b.active) return;
  const float r = BALL_R;
  for (int y = max(stripTop, (int)(b.y - r - 1)); y <= min(stripTop + STRIP_H - 1, (int)(b.y + r + 1)); ++y)
    for (int x = max(0, (int)(b.x - r - 1)); x <= min(W - 1, (int)(b.x + r + 1)); ++x) {
      float dx = x + 0.5f - b.x, dy = y + 0.5f - b.y, d2 = dx * dx + dy * dy;
      if (d2 > r * r) continue;
      // tennis ball: yellow-green with a white seam that rolls with it
      float cs = fcos(b.spin), sn = fsin(b.spin);
      float u = dx * cs - dy * sn, v = dx * sn + dy * cs;
      float seam = fabsf(v - 0.12f * u * u * (u > 0 ? 1 : -1) * 0.8f);
      float k = 1.1f - 0.08f * (dx + dy) - (d2 > r * r * 0.7f ? 0.2f : 0);
      plot(x, y, seam < 0.7f ? shade({250, 250, 240}, k) : shade({200, 235, 40}, k));
    }
}

void holeDraw() {
  if (!hole.active || hole.w < 1) return;
  const float cy = DOG_FLOOR + 1, a = hole.w / 2, bh = fmaxf(1.5f, hole.w * 0.09f);
  for (int y = max(stripTop, (int)(cy - bh - 1)); y <= min(stripTop + STRIP_H - 1, (int)(cy + bh + 2)); ++y)
    for (int x = max(0, (int)(hole.x - a - 3)); x <= min(W - 1, (int)(hole.x + a + 3)); ++x) {
      float nx = (x + 0.5f - hole.x) / a, ny = (y + 0.5f - cy) / bh, d = nx * nx + ny * ny;
      if (d < 1) plot(x, y, rgb(18, 10, 4));
      else if (d < 1.6f) plot(x, y, shade({120, 80, 45}, 1.1f - 0.4f * (d - 1)));   // dirt rim
    }
}

void dirtDraw() {
  for (auto& p : dirt)
    if (p.t > 0) { blend((int)p.x, (int)p.y, {130, 85, 45}, 1); blend((int)p.x + 1, (int)p.y, {100, 65, 35}, 0.8f); }
}

// fur color: slightly warm white, darker toward the bottom, gray at the outline
inline uint16_t fur(float k) { return shade({250, 248, 240}, k); }

void dogDraw() {
  const Dog& d = dog;
  if (!dogVisible()) return;
  const float s = d.scale;
  float fc = d.face;
  if (fabsf(fc) < 0.15f) fc = fc < 0 ? -0.15f : 0.15f;
  const float walking = d.state == WALK ? 1.0f : 0.0f;
  const float bounce = walking * fabsf(fsin(d.gait)) * 1.5f;
  const float baseY = DOG_FLOOR - d.hop + d.sink;
  const float dig = d.state == DIG ? fsin(d.dig) : 0;     // front paws scrabbling
  // the body tips back when sitting; the head rises a little and dips when eating
  const float tilt = -0.32f * d.sit;
  const float ct = fcos(tilt), st = fsin(tilt);
  const float headY = -46 - bounce - 4 * d.sit + 12 * d.eat, headX = DOG_HEAD_X + 3 * d.eat;
  const float tailAng = fsin(d.wag) * 0.45f;
  const float turnDark = 0.7f + 0.3f * fabsf(d.face);
  const bool blink = d.blink > 0;

  int xa = (int)(d.x - 46 * s) - 1, xb = (int)(d.x + 46 * s) + 1;
  int ya = max((int)(baseY - 74 * s) - 1, stripTop), yb = min((int)baseY + 1, stripTop + STRIP_H - 1);
  if (d.sink > 0) yb = min(yb, (int)DOG_FLOOR);           // the part in the hole is hidden
  xa = max(xa, 0); xb = min(xb, W - 1);

  const float invX = 1.0f / (fc * s), invS = 1.0f / s;
  float pawCx[4], pawLift[4];   // paw positions depend only on the walk phase
  {
    const float pawX[4] = {-20, -11, 7, 15};
    for (int i = 0; i < 4; ++i) {
      float ph = fsin(d.gait + (i & 1 ? 3.14159f : 0) + (i < 2 ? 1.6f : 0));
      pawCx[i] = pawX[i] + walking * ph * 3.0f;
      pawLift[i] = walking * fmaxf(0, ph) * 1.5f;
      if (i >= 2) { pawCx[i] += dig * 3; pawLift[i] += fmaxf(0, dig) * 3; }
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
  // soft shadow on the grass, smaller while the dog is in the air
  if (d.sink > 0) return;
  float sw = 28 * s * fmaxf(0.3f, 1 - d.hop / 150);
  for (int x = (int)(d.x - sw); x <= (int)(d.x + sw); ++x) blend(x, (int)DOG_FLOOR + 1, {0, 0, 0}, 0.5f * fmaxf(0.3f, 1 - d.hop / 150));
}

// ---------- night garden (dog mode background) ----------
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

void begin() {
  moonInit();
  grassInit();
  randomSeed(esp_random());
  aquarium::begin();
}

void setMode(Mode m) {
  if (m == mode) return;
  mode = m;
  for (auto& w : wings) w.alive = false;
  clockface::invalidate();
}
Mode getMode() { return mode; }
const char* modeName(Mode m) { static const char* const N[] = {"fish", "dog", "clock"}; return N[m]; }

String nextMode() {
  setMode((Mode)((mode + 1) % 3));
  return String("ok mode ") + modeName(mode);
}

String feed(int n) {
  if (mode == DOG) {
    auto count = [] { int c = 0; for (auto& w : wings) c += w.alive; return c; };
    int before = count();
    for (int i = 0; i < n && i < NWING; ++i) dropWing();
    int k = count() - before;
    if (!k) return "err the dog still has food";
    return k == 1 ? String("ok a chicken wing for the dog") : "ok " + String(k) + " chicken wings for the dog";
  }
  if (mode == FISH) return "ok dropped " + String(aquarium::feed(n));
  return "err feed: switch to fish or dog";
}

String knockTop() {
  switch (mode) {
    case FISH: return feed(4);
    case DOG: return feed(1);
    default: {
      clockface::timerClose();
      clockface::setStyle((clockface::Style)((clockface::style() + 1) % clockface::S_NSTYLE));
      return String("ok clock ") + clockface::styleName(clockface::style());
    }
  }
}

String knockSide() {
  switch (mode) {
    case FISH: aquarium::trim(); return "ok plants trimmed";
    case DOG: throwBall(); return "ok ball thrown";
    default: return clockface::timerToggle() ? "ok timer started" : "ok timer stopped";
  }
}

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

void update(float dt) {
  now += dt;
  aquarium::tick(dt);      // the fish keep living (and getting hungry) in every mode
  if (mode == FISH) aquarium::update(dt);
  if (mode == DOG) {
    wingsUpdate(dt);
    ballUpdate(dt);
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
      if (part(1)) aquarium::draw();
      break;
    case DOG:
      if (part(1)) skyDraw();
      if (part(1)) cloudsDraw();
      if (overlay && part(0)) clockface::drawOverlay(true);
      if (part(2)) kennelDraw();
      if (part(3)) flowersDraw();
      if (part(4)) grassDraw();
      if (part(5)) holeDraw();
      if (part(6)) { dogDraw(); ballDraw(); dirtDraw(); }
      if (part(5)) for (auto& w : wings) wingDraw(w);
      if (part(7)) { firefliesDraw(); butterfliesDraw(); }
      break;
  }
}

String profile() {
  static const char* const NAMES[3][8] = {
    {"overlay", "aquarium", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
    {"overlay", "sky+clouds", "kennel", "flowers", "grass", "hole+food", "dog+ball", "flies"},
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
