// Fish tank firmware: animated scene, controlled over Bluetooth LE (PIN pairing) or serial.
#include <Arduino.h>
#include "display.h"
#include "scene.h"
#include "commands.h"
#include "ble.h"
#include "imu.h"

static uint16_t strip[lcd::W * scene::STRIP_H];
static constexpr uint32_t FRAME_MS = 33;   // cap at about 30 fps

static void drawFrame() {
  for (int y = 0; y < lcd::H; y += scene::STRIP_H) {
    scene::render(y, strip);
    lcd::pushRows(y, scene::STRIP_H, strip);
  }
}

static void handle(const char* line, const char* from) {
  String reply = commands::run(line);
  Serial.printf("%s> %s\r\n%s\r\n", from, line, reply.c_str());
  ble::publish(commands::stateJson());
}

// Collect a line from the serial port; returns true when one is complete.
static bool serialLine(char* buf, size_t len) {
  static size_t n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (!n) continue;
      buf[n] = 0;
      n = 0;
      return true;
    }
    if (n < len - 1) buf[n++] = c;
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  Serial.println("\r\nFishtank firmware v0.3 (Bluetooth, taps, dog)");
  lcd::begin();
  scene::begin();
  scene::update(0);
  drawFrame();                 // draw one frame before the light comes on
  commands::begin();           // sets the backlight
  if (!imu::begin()) Serial.println("imu: not found, taps disabled");
  ble::begin("Fishtank");
  ble::publish(commands::stateJson());
  Serial.println("Type 'help' for commands.");
}

void loop() {
  static uint32_t last = millis(), statTime = last, frames = 0;
  static char line[129], serialBuf[129];
  uint32_t start = millis();
  float dt = (start - last) / 1000.0f;
  last = start;
  if (dt > 0.1f) dt = 0.1f;

  while (ble::nextCommand(line, sizeof line)) handle(line, "ble");
  if (serialLine(serialBuf, sizeof serialBuf)) handle(serialBuf, "serial");
  switch (imu::nextEvent()) {   // knocks on the tank: double = feed (like the stock firmware)
    case imu::DOUBLE_TAP: handle("feed", "knock"); break;
    case imu::TAP: scene::tap(); Serial.println("knock> tap"); break;
    default: break;
  }

  scene::update(dt);
  drawFrame();

  ++frames;
  if (start - statTime >= 10000) {
    Serial.printf("fps=%.1f free_heap=%u\r\n", frames * 1000.0f / (start - statTime), ESP.getFreeHeap());
    statTime = start;
    frames = 0;
  }
  uint32_t spent = millis() - start;
  if (spent < FRAME_MS) delay(FRAME_MS - spent);
}
