// Fish tank firmware, step 1: animated scene (no Bluetooth yet).
#include <Arduino.h>
#include "display.h"
#include "scene.h"

static uint16_t strip[lcd::W * scene::STRIP_H];
static constexpr uint32_t FRAME_MS = 33;   // cap at about 30 fps

void setup() {
  Serial.begin(115200);
  Serial.println("\r\nFishtank firmware v0.1 (scene only)");
  lcd::begin();
  scene::begin();
  scene::update(0);
  for (int y = 0; y < lcd::H; y += scene::STRIP_H) {   // draw one frame before the light comes on
    scene::render(y, strip);
    lcd::pushRows(y, scene::STRIP_H, strip);
  }
  lcd::backlight(true);
}

void loop() {
  static uint32_t last = millis(), statTime = last, frames = 0;
  uint32_t start = millis();
  float dt = (start - last) / 1000.0f;
  last = start;
  if (dt > 0.1f) dt = 0.1f;

  scene::update(dt);
  for (int y = 0; y < lcd::H; y += scene::STRIP_H) {
    scene::render(y, strip);
    lcd::pushRows(y, scene::STRIP_H, strip);
  }

  ++frames;
  if (start - statTime >= 5000) {
    Serial.printf("fps=%.1f free_heap=%u\r\n", frames * 1000.0f / (start - statTime), ESP.getFreeHeap());
    statTime = start;
    frames = 0;
  }
  uint32_t spent = millis() - start;
  if (spent < FRAME_MS) delay(FRAME_MS - spent);
}
