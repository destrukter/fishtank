#include "imu.h"
#include "persist.h"
#include <Wire.h>
#include <algorithm>
#include <memory>
#include <new>

namespace {
constexpr int PIN_SDA = 32, PIN_SCL = 33;
constexpr uint8_t REG_SMPLRT_DIV = 0x19, REG_CONFIG = 0x1A, REG_GYRO_CONFIG = 0x1B,
                  REG_ACCEL_CONFIG = 0x1C, REG_ACCEL_XOUT_H = 0x3B, REG_PWR_MGMT_1 = 0x6B,
                  REG_WHO_AM_I = 0x75;
constexpr float ACCEL_LSB_PER_G = 8192.0f;   // +-4 g range
constexpr float GYRO_LSB_PER_DPS = 65.5f;    // +-500 deg/s range
// Movement guard: picking up, tilting or sliding the tank must not count as knocks.
constexpr float MOVE_GYRO_DPS = 30.0f;       // smoothed rotation rate that means "being moved"
constexpr float MOVE_SHAKE_G = 0.10f;        // smoothed gravity-free acceleration that means "being moved"
constexpr uint32_t MOVE_HOLD_MS = 800;       // stay deaf this long after the movement stops

uint8_t addr = 0;
QueueHandle_t events;

// Knock recognition, tuned by the calibration in the app and kept in flash.
struct KnockParams {
  uint16_t version;
  float threshold;      // g: a knock is a gravity-free spike above this
  uint16_t refractory;  // ms: one knock rings this long, ignore that as a second knock
  uint16_t dblMin, dblMax;   // ms: the second knock of a double comes this long after the first
  float topRatio;       // share of the first 30 ms of energy on Z above which a knock counts as "top"
};
constexpr uint16_t PARAMS_VERSION = 1;
const KnockParams DEFAULTS = {PARAMS_VERSION, 0.30f, 250, 250, 700, 0.5f};
KnockParams P = DEFAULTS;
volatile float thresholdG = 0.30f;   // P.threshold, readable from both cores

// latest values, written by the sensor task (single floats: no torn reads on ESP32)
volatile float gx = 0, gy = 0, gz = 1;   // low-passed gravity
volatile float lastPeak = 0;
volatile float gyroSmooth = 0, shakeSmooth = 0;
volatile bool moving = false;
float biasX = 0, biasY = 0, biasZ = 0;       // gyro zero offsets: measured at boot, then kept up to date
uint32_t rawHash = 0;                        // of the last raw sample: a stuck sensor repeats it exactly
volatile int restarts = 0;                   // sensor restarts after it stopped answering
volatile bool sensorOk = true;

bool writeReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool readRegs(uint8_t reg, uint8_t* out, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; ++i) out[i] = Wire.read();
  return true;
}

// Accelerometer (g) and gyro (deg/s, raw, without bias correction) in one burst read.
bool readMotion(float& x, float& y, float& z, float& wx, float& wy, float& wz) {
  uint8_t b[14];
  if (!readRegs(REG_ACCEL_XOUT_H, b, 14)) return false;
  uint32_t h = 2166136261u;
  for (uint8_t v : b) h = (h ^ v) * 16777619u;
  rawHash = h;
  x = (int16_t)(b[0] << 8 | b[1]) / ACCEL_LSB_PER_G;
  y = (int16_t)(b[2] << 8 | b[3]) / ACCEL_LSB_PER_G;
  z = (int16_t)(b[4] << 8 | b[5]) / ACCEL_LSB_PER_G;
  wx = (int16_t)(b[8] << 8 | b[9]) / GYRO_LSB_PER_DPS;     // bytes 6-7 are the temperature
  wy = (int16_t)(b[10] << 8 | b[11]) / GYRO_LSB_PER_DPS;
  wz = (int16_t)(b[12] << 8 | b[13]) / GYRO_LSB_PER_DPS;
  return true;
}

// Volatile sensor settings, lost at power-off (and after a sensor reset).
bool configure() {
  bool ok = writeReg(REG_PWR_MGMT_1, 0x01)            // wake up, gyro PLL clock
         && writeReg(REG_CONFIG, 0x01)                // low-pass 184 Hz: keep the tap spikes
         && writeReg(REG_SMPLRT_DIV, 4)               // 1 kHz / 5 = 200 Hz
         && writeReg(REG_ACCEL_CONFIG, 0x08)          // +-4 g
         && writeReg(REG_GYRO_CONFIG, 0x08);          // +-500 deg/s
  delay(50);
  return ok;
}

// The sensor stopped answering, or sends the same bytes over and over: restart the bus and the sensor.
void restartSensor(const char* why) {
  ++restarts;
  sensorOk = false;
  Serial.printf("[imu] sensor %s: restarting it (restart %d)\r\n", why, (int)restarts);
  Wire.end();
  delay(10);
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  writeReg(REG_PWR_MGMT_1, 0x80);                    // device reset
  delay(100);
  bool ok = configure();
  Serial.printf("[imu] restart %s\r\n", ok ? "worked" : "failed, trying again later");
}

// Average the gyro for half a second at boot (the tank is assumed to stand still).
void calibrateGyro() {
  float sx = 0, sy = 0, sz = 0;
  int n = 0;
  for (int i = 0; i < 100; ++i, delay(5)) {
    float x, y, z, wx, wy, wz;
    if (!readMotion(x, y, z, wx, wy, wz)) continue;
    sx += wx; sy += wy; sz += wz; ++n;
  }
  if (n) { biasX = sx / n; biasY = sy / n; biasZ = sz / n; }
  Serial.printf("imu: gyro bias (%.1f %.1f %.1f) deg/s from %d samples\r\n", biasX, biasY, biasZ, n);
}

const char* chipName(uint8_t who) {
  switch (who) {
    case 0x68: return "MPU6050";
    case 0x70: return "MPU6500";
    case 0x71: return "MPU9250";
    case 0x19: return "MPU6886";
    default:   return "unknown";
  }
}

// ---------- calibration ----------
// The app walks the user through: keep still, knock once on top (several times), knock twice on top,
// knock on the sides. Meanwhile every spike above a low threshold is recorded with its strength and
// direction; afterwards the knock parameters are chosen to separate the three kinds as well as possible.
enum CalStep : uint8_t { CAL_OFF, CAL_STILL, CAL_TOP, CAL_DOUBLE, CAL_SIDE };
const char* const STEP_NAMES[] = {"off", "still", "top", "double", "side"};
struct Spike { uint32_t t; float peak, ratio; uint16_t len; uint8_t step; };   // len: ms above the capture threshold
constexpr int MAX_SPIKES = 300;
Spike* spikes = nullptr;                  // allocated only while calibrating (static RAM is full)
volatile int nSpikes = 0;
volatile CalStep calStep = CAL_OFF;
volatile float noiseMax = 0;              // strongest wobble while the tank was left alone
volatile int calCount[5] = {0};           // knocks (groups of spikes) seen per step
uint32_t lastSpikeAt[5] = {0};
constexpr uint32_t KNOCK_GAP_MS = 800;    // spikes closer than this belong to the same knock (or double)
portMUX_TYPE calMux = portMUX_INITIALIZER_UNLOCKED;
String calResult;                         // summary of the last calibration

float calThreshold() { return std::max(0.07f, noiseMax * 1.6f); }

// Called for every sample while calibrating: cut the signal into spikes.
void calCapture(uint32_t now, float peak, float dx, float dy, float dz) {
  static bool in = false;
  static uint32_t start, lastAbove;
  static float pk, ex, ey, ez, level;
  static int n, below;
  CalStep step = calStep;
  if (step == CAL_STILL) { if (peak > noiseMax) noiseMax = peak; in = false; return; }
  const float thr = calThreshold();
  const float prevLevel = level;
  level = std::max(peak, level * 0.85f);           // recent strength, fades within ~30 ms
  auto record = [&]() {
    portENTER_CRITICAL(&calMux);
    if (spikes && nSpikes < MAX_SPIKES) {
      spikes[nSpikes++] = {start, pk, ez / (ex + ey + ez + 1e-9f), (uint16_t)std::min<uint32_t>(lastAbove - start, 2000), (uint8_t)step};
      if (start - lastSpikeAt[step] > KNOCK_GAP_MS) calCount[step]++;
      lastSpikeAt[step] = start;
    }
    portEXIT_CRITICAL(&calMux);
  };
  // a new hit while the last one still rings: a sudden jump to well above the fading level
  if (in && now - start > 40 && peak > thr * 2 && peak > prevLevel * 2.2f) {
    record();
    in = false;
  }
  if (!in) {
    if (peak <= thr) return;
    in = true; start = lastAbove = now; pk = peak; ex = dx * dx; ey = dy * dy; ez = dz * dz; n = 1; below = 0;
    return;
  }
  if (n < 6) { ex += dx * dx; ey += dy * dy; ez += dz * dz; }   // direction from the first 30 ms
  ++n;
  if (peak > pk) pk = peak;
  below = peak < thr ? below + 1 : 0;
  if (peak >= thr) lastAbove = now;
  if (below < 3 || n < 6) return;                                // ends after 15 ms below the threshold
  in = false;
  record();
}

// One knock (or one double knock) as recorded: its spikes, in time order.
struct Group { int first, count; };

int groupsOf(CalStep step, Group* out, int max) {
  int n = 0;
  uint32_t last = 0;
  for (int i = 0; i < nSpikes; ++i) {
    if (spikes[i].step != step) continue;
    if (n == 0 || spikes[i].t - last > KNOCK_GAP_MS) {
      if (n == max) break;
      out[n++] = {i, 0};
    }
    // count spikes of this step only; indices of other steps never fall inside a group
    out[n - 1].count = i - out[n - 1].first + 1;
    last = spikes[i].t;
  }
  return n;
}

float percentile(float* v, int n, float q) {
  if (!n) return 0;
  std::sort(v, v + n);
  int i = (int)(q * (n - 1) + 0.5f);
  return v[i];
}

String analyse(KnockParams& out) {
  struct Work { Group top[40], dbl[40], side[40]; float peaks[120], ring[80], gaps[40], rt[80], rs[40]; };
  std::unique_ptr<Work> w(new (std::nothrow) Work);
  if (!w) return "err calibration: out of memory";
  Group *top = w->top, *dbl = w->dbl, *side = w->side;
  int nt = groupsOf(CAL_TOP, top, 40), nd = groupsOf(CAL_DOUBLE, dbl, 40), ns = groupsOf(CAL_SIDE, side, 40);
  if (nt < 3 || nd < 3 || ns < 3)
    return "err calibration: need at least 3 knocks of each kind (top " + String(nt) + ", double " +
           String(nd) + ", side " + String(ns) + ")";
  out = P;
  out.version = PARAMS_VERSION;

  // 1. threshold: comfortably below the weakest deliberate knock, well above the resting wobble
  float* peaks = w->peaks;
  int np = 0;
  for (int i = 0; i < nt; ++i) peaks[np++] = spikes[top[i].first].peak;
  for (int i = 0; i < ns; ++i) peaks[np++] = spikes[side[i].first].peak;
  for (int i = 0; i < nd; ++i) peaks[np++] = spikes[dbl[i].first].peak;
  float weak = percentile(peaks, np, 0.1f);
  out.threshold = std::min(1.5f, std::max({0.06f, (float)noiseMax * 2.5f, weak * 0.5f}));

  // 2. ringing: how long single knocks stay above that threshold
  float* ring = w->ring;
  int nr = 0;
  // A knock rings out roughly exponentially: from how long it stayed above the low capture threshold,
  // estimate how long it stays above the new one.
  const float capThr = calThreshold();
  auto ringOf = [&](const Group& g) {
    uint32_t t0 = spikes[g.first].t;
    float end = 0;
    for (int k = g.first; k < g.first + g.count; ++k) {
      const Spike& sp = spikes[k];
      if (sp.step != spikes[g.first].step || sp.peak <= out.threshold) continue;
      float frac = sp.peak > capThr * 1.01f ? logf(sp.peak / out.threshold) / logf(sp.peak / capThr) : 1;
      end = std::max(end, (float)(sp.t - t0) + sp.len * std::min(1.0f, frac));
    }
    return end;
  };
  for (int i = 0; i < nt; ++i) ring[nr++] = ringOf(top[i]);
  for (int i = 0; i < ns; ++i) ring[nr++] = ringOf(side[i]);
  float ringMs = percentile(ring, nr, 0.9f);

  // 3. double knocks: the second knock is the first strong spike after the first knock's ringing
  float* gaps = w->gaps;
  int ng = 0;
  for (int i = 0; i < nd; ++i) {
    const Spike& a = spikes[dbl[i].first];
    int best = -1;
    for (int k = dbl[i].first + 1; k < dbl[i].first + dbl[i].count; ++k) {
      const Spike& b = spikes[k];
      if (b.step != CAL_DOUBLE || b.peak < out.threshold) continue;
      if (b.t - a.t > ringMs && b.peak > a.peak * 0.35f) { best = k; break; }
    }
    if (best < 0)   // fall back to the strongest spike after 120 ms
      for (int k = dbl[i].first + 1; k < dbl[i].first + dbl[i].count; ++k)
        if (spikes[k].step == CAL_DOUBLE && spikes[k].t - a.t > 120 && (best < 0 || spikes[k].peak > spikes[best].peak)) best = k;
    if (best >= 0) gaps[ng++] = spikes[best].t - a.t;
  }
  if (ng < 2) return "err calibration: could not find the second knock of the double knocks, try again";
  float gapMin = percentile(gaps, ng, 0.0f), gapMax = percentile(gaps, ng, 1.0f);
  float refr = std::min(500.0f, std::max(100.0f, ringMs + 30));
  if (refr > gapMin * 0.85f) refr = std::max(90.0f, gapMin * 0.85f);   // quick doubles win over long ringing
  out.refractory = (uint16_t)refr;
  out.dblMin = (uint16_t)std::max(refr + 10, gapMin * 0.65f);
  // generous upper end: everyday double knocks are often slower than the careful ones (but a single
  // knock only acts after this time has passed without a second one, so keep it below a second)
  out.dblMax = (uint16_t)std::min(1000.0f, std::max({out.dblMin + 250.0f, gapMax * 1.5f + 80, 450.0f}));

  // 4. top or side: the split of the Z share that misclassifies the fewest recorded knocks
  float *rt = w->rt, *rs = w->rs;
  int nrt = 0, nrs = 0;
  for (int i = 0; i < nt; ++i) rt[nrt++] = spikes[top[i].first].ratio;
  for (int i = 0; i < nd; ++i) rt[nrt++] = spikes[dbl[i].first].ratio;
  for (int i = 0; i < ns; ++i) rs[nrs++] = spikes[side[i].first].ratio;
  float medT = percentile(rt, nrt, 0.5f), medS = percentile(rs, nrs, 0.5f);
  float bestB = 0.5f;
  int bestErr = 1 << 30;
  float mid = (medT + medS) / 2;
  for (int c = 1; c < 100; ++c) {
    float b = c / 100.0f;
    int err = 0;
    for (int i = 0; i < nrt; ++i) err += rt[i] <= b;
    for (int i = 0; i < nrs; ++i) err += rs[i] > b;
    if (err < bestErr || (err == bestErr && fabsf(b - mid) < fabsf(bestB - mid))) { bestErr = err; bestB = b; }
  }
  out.topRatio = bestB;
  int okTop = 0, okSide = 0, okDbl = 0;
  for (int i = 0; i < nrt; ++i) okTop += rt[i] > bestB;
  for (int i = 0; i < nrs; ++i) okSide += rs[i] <= bestB;
  for (int i = 0; i < ng; ++i) okDbl += gaps[i] >= out.dblMin && gaps[i] <= out.dblMax;

  char s[200];
  snprintf(s, sizeof s,
           "ok calibrated: threshold %.2f g, echo %u ms, double %u-%u ms, top above %.2f. "
           "Recognised: top %d/%d, side %d/%d, double %d/%d",
           out.threshold, out.refractory, out.dblMin, out.dblMax, out.topRatio, okTop, nrt, okSide, nrs, okDbl, nd);
  Serial.printf("[cal] noise=%.3f weak=%.2f ring=%.0f gaps=%.0f-%.0f medians top=%.2f side=%.2f\r\n",
                (float)noiseMax, weak, ringMs, gapMin, gapMax, medT, medS);
  return s;
}

// 200 Hz: remove gravity with a low-pass, a tap is a short spike in what is left.
void task(void*) {
  constexpr float DT = 0.005f;
  // One knock rings for ~200 ms (impact, then a rebound the other way): ignore that as a second tap.
  float lx = 0, ly = 0, lz = 1;
  bool primed = false;
  uint32_t lastTap = 0, pendingTap = 0, movingUntil = 0;
  int sampling = 0;
  float ex = 0, ey = 0, ez = 0;
  int failures = 0, repeats = 0;
  uint32_t prevHash = 0, calmSince = 0, movingSince = 0;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(5));
    float x, y, z, rx, ry, rz;
    if (!readMotion(x, y, z, rx, ry, rz)) {
      if (++failures >= 40) {                        // 200 ms without an answer
        restartSensor("stopped answering");
        failures = 0;
        wake = xTaskGetTickCount();
      }
      continue;
    }
    failures = 0;
    repeats = rawHash == prevHash ? repeats + 1 : 0; // real readings always have some noise
    prevHash = rawHash;
    if (repeats >= 400) {                            // 2 s of identical data
      restartSensor("is stuck");
      repeats = 0;
      wake = xTaskGetTickCount();
      continue;
    }
    if (!sensorOk) { sensorOk = true; Serial.println("[imu] sensor answering again"); }
    float wx = rx - biasX, wy = ry - biasY, wz = rz - biasZ;
    if (!primed) { lx = x; ly = y; lz = z; primed = true; }
    const float k = DT / 0.5f;                       // 0.5 s time constant
    lx += (x - lx) * k; ly += (y - ly) * k; lz += (z - lz) * k;
    gx = lx; gy = ly; gz = lz;
    float dx = x - lx, dy = y - ly, dz = z - lz;
    float peak = sqrtf(dx * dx + dy * dy + dz * dz);
    uint32_t now = millis();
    const uint32_t REFRACTORY_MS = P.refractory, DOUBLE_MIN_MS = P.dblMin, DOUBLE_MAX_MS = P.dblMax;
    if (calStep != CAL_OFF) {                        // calibrating: record, do not act
      calCapture(now, peak, dx, dy, dz);
      pendingTap = 0;
      sampling = 0;
      continue;
    }

    // A knock is a ~50 ms blip; handling the tank rotates it or shakes it for much longer.
    const float km = DT / 0.3f;                      // 0.3 s smoothing
    float rate = sqrtf(wx * wx + wy * wy + wz * wz);
    if (now - lastTap > REFRACTORY_MS + 50) {        // a knock's own ringing is not movement
      gyroSmooth += (rate - gyroSmooth) * km;
      shakeSmooth += (peak - shakeSmooth) * km;
    }
    // Keep the gyro zero up to date. If the accelerometer is calm, the tank is not turning (turning
    // would change the direction of gravity), so whatever the gyro shows is its offset. Without this, a
    // tank that was not quite still at power-on believes it is being moved and ignores every knock.
    if (shakeSmooth < 0.03f && peak < 0.06f) {
      if (!calmSince) calmSince = now ? now : 1;
      if (now - calmSince > 1500) {
        const float kb = DT / 2.0f;                  // 2 s time constant
        biasX += (rx - biasX) * kb; biasY += (ry - biasY) * kb; biasZ += (rz - biasZ) * kb;
      }
    } else {
      calmSince = 0;
    }
    if (gyroSmooth > MOVE_GYRO_DPS || shakeSmooth > MOVE_SHAKE_G) movingUntil = now + MOVE_HOLD_MS;
    bool nowMoving = (int32_t)(movingUntil - now) > 0;
    if (nowMoving && !moving) movingSince = now;
    if (nowMoving && now - movingSince > 15000) {     // nobody carries a tank around for that long
      Serial.printf("[imu] 'moving' for 15 s (gyro=%.0f shake=%.2f): bias (%.1f %.1f %.1f), relearning\r\n",
                    (float)gyroSmooth, (float)shakeSmooth, biasX, biasY, biasZ);
      movingSince = now;
    }
    if (nowMoving != moving) {
      moving = nowMoving;
      Serial.printf("[imu] %s (gyro=%.0f deg/s shake=%.2fg)\r\n", moving ? "moving: knocks ignored" : "still again",
                    (float)gyroSmooth, (float)shakeSmooth);
    }
    if (moving) {                                    // forget anything half-detected
      pendingTap = 0;
      sampling = 0;
      if (peak > thresholdG) lastTap = now;
      continue;
    }

    if (peak > thresholdG && now - lastTap > REFRACTORY_MS) {
      lastPeak = peak;
      lastTap = now;
      sampling = 6;                                  // judge the direction over the first 30 ms
      ex = ey = ez = 0;
    }
    if (sampling > 0) {
      ex += dx * dx; ey += dy * dy; ez += dz * dz;
      if (--sampling == 0) {
        // Top knocks push along Z (the sensor lies flat); side knocks along X or Y.
        bool top = ez > P.topRatio * (ex + ey + ez);
        const char* face = top ? "top" : ex > ey ? "side-X" : "side-Y";
        Serial.printf("[tap] t=%lu.%03lu %s peak=%.2fg energy=(%.2f %.2f %.2f) g=(%+.2f %+.2f %+.2f)\r\n",
                      lastTap / 1000, lastTap % 1000, face, (float)lastPeak, ex, ey, ez, lx, ly, lz);
        if (!top) {
          imu::Event e = imu::SIDE_TAP;
          xQueueSend(events, &e, 0);
        } else if (pendingTap && lastTap - pendingTap >= DOUBLE_MIN_MS && lastTap - pendingTap <= DOUBLE_MAX_MS) {
          imu::Event e = imu::DOUBLE_TAP;
          xQueueSend(events, &e, 0);
          pendingTap = 0;
        } else {
          pendingTap = lastTap;
        }
      }
    }
    if (pendingTap && now - pendingTap > DOUBLE_MAX_MS) {   // no second top tap came
      imu::Event e = imu::TAP;
      xQueueSend(events, &e, 0);
      pendingTap = 0;
    }
  }
}
}  // namespace

namespace imu {
void loadSettings();

bool begin() {
  events = xQueueCreate(8, sizeof(Event));
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  String found;
  for (uint8_t a = 0x08; a < 0x78; ++a) {             // presence check only, nothing is written
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      char s[6];
      snprintf(s, sizeof s, " 0x%02X", a);
      found += s;
      if ((a == 0x68 || a == 0x69) && !addr) addr = a;
    }
  }
  Serial.printf("imu: i2c scan (SDA %d, SCL %d):%s\r\n", PIN_SDA, PIN_SCL,
                found.length() ? found.c_str() : " nothing found");
  if (!addr) return false;
  uint8_t who = 0;
  readRegs(REG_WHO_AM_I, &who, 1);
  Serial.printf("imu: 0x%02X WHO_AM_I=0x%02X (%s)\r\n", addr, who, chipName(who));
  bool ok = configure();
  if (!ok) { Serial.println("imu: configuration failed"); addr = 0; return false; }
  calibrateGyro();
  loadSettings();
  xTaskCreatePinnedToCore(task, "imu", 3072, nullptr, 2, nullptr, 0);
  return true;
}

bool present() { return addr != 0; }

const char* health() {
  if (!addr) return "none";
  if (!sensorOk) return "error";
  return moving ? "moving" : "ok";
}

Event nextEvent() {
  Event e;
  if (!events || xQueueReceive(events, &e, 0) != pdTRUE) return NONE;
  return e;
}

void loadSettings() {
  KnockParams p;
  if (persist::load("knock", &p, sizeof p) && p.version == PARAMS_VERSION) {
    P = p;
    Serial.printf("imu: knock settings from flash: threshold %.2f g, echo %u ms, double %u-%u ms, top above %.2f\r\n",
                  P.threshold, P.refractory, P.dblMin, P.dblMax, P.topRatio);
  }
  thresholdG = P.threshold;
}

void setThreshold(float g) {
  thresholdG = g;
  P.threshold = g;
  persist::save("knock", &P, sizeof P);
}

void calStart() {
  if (!spikes) spikes = (Spike*)malloc(sizeof(Spike) * MAX_SPIKES);
  portENTER_CRITICAL(&calMux);
  nSpikes = 0;
  for (int i = 0; i < 5; ++i) { calCount[i] = 0; lastSpikeAt[i] = 0; }
  portEXIT_CRITICAL(&calMux);
  noiseMax = 0;
  calStep = CAL_STILL;
  Serial.println("[cal] started: keep still");
}

bool calSetStep(const char* name) {
  for (int i = CAL_STILL; i <= CAL_SIDE; ++i)
    if (!strcmp(name, STEP_NAMES[i])) {
      if (calStep == CAL_OFF) calStart();
      // redoing a step: forget what it recorded before
      portENTER_CRITICAL(&calMux);
      int k = 0;
      for (int j = 0; j < nSpikes; ++j) if (spikes[j].step != i) spikes[k++] = spikes[j];
      nSpikes = k;
      calCount[i] = 0;
      lastSpikeAt[i] = 0;
      portEXIT_CRITICAL(&calMux);
      if (i == CAL_STILL) noiseMax = 0;
      calStep = (CalStep)i;
      Serial.printf("[cal] step %s (spike threshold %.2f g)\r\n", name, calThreshold());
      return true;
    }
  return false;
}

String calFinish() {
  if (calStep == CAL_OFF) return "err calibration: not started";
  calStep = CAL_OFF;
  delay(20);                                        // let the sensor task leave calCapture
  KnockParams p;
  String r = analyse(p);
  if (r.startsWith("ok")) {
    P = p;
    thresholdG = P.threshold;
    persist::save("knock", &P, sizeof P);
  }
  calResult = r.substring(3);
  Serial.printf("[cal] %s\r\n", r.c_str());
  free(spikes);
  spikes = nullptr;
  nSpikes = 0;
  return r;
}

void calCancel() {
  calStep = CAL_OFF;
  delay(20);
  free(spikes);
  spikes = nullptr;
  nSpikes = 0;
  Serial.println("[cal] cancelled");
}

String calResetDefaults() {
  P = DEFAULTS;
  thresholdG = P.threshold;
  persist::save("knock", &P, sizeof P);
  calResult = "";
  return "ok knock settings back to the defaults";
}

String calJson() {
  char s[48];
  snprintf(s, sizeof s, "\"%s\",\"calN\":%d", STEP_NAMES[calStep], calCount[calStep]);
  return s;
}

int calProgress() { return calStep * 1000 + calCount[calStep]; }

const String& calSummary() { return calResult; }
float threshold() { return thresholdG; }

String status() {
  if (!addr) return "no sensor";
  float x = gx, y = gy, z = gz;
  float roll = atan2f(y, z) * 57.2958f, pitch = atan2f(-x, sqrtf(y * y + z * z)) * 57.2958f;
  char s[240];
  snprintf(s, sizeof s, "gravity=(%+.2f %+.2f %+.2f)g roll=%+.0f pitch=%+.0f gyro=%.0fdps bias=(%.1f %.1f %.1f) %s "
           "last_peak=%.2fg threshold=%.2fg restarts=%d",
           x, y, z, roll, pitch, (float)gyroSmooth, biasX, biasY, biasZ, moving ? "MOVING" : "still",
           (float)lastPeak, (float)thresholdG, (int)restarts);
  return s;
}

}  // namespace imu
