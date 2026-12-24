#include "imu.h"
#include <Wire.h>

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
volatile float thresholdG = 0.30f;
QueueHandle_t events;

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

// 200 Hz: remove gravity with a low-pass, a tap is a short spike in what is left.
void task(void*) {
  constexpr float DT = 0.005f;
  // One knock rings for ~200 ms (impact, then a rebound the other way): ignore that as a second tap.
  constexpr uint32_t REFRACTORY_MS = 250, DOUBLE_MIN_MS = 250, DOUBLE_MAX_MS = 700;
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
        bool top = ez > ex + ey;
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

void setThreshold(float g) { thresholdG = g; }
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
