// Fish tank firmware: animated scene, controlled over Bluetooth LE (PIN pairing) or serial.
#include <Arduino.h>
#include "display.h"
#include "scene.h"
#include "commands.h"
#include "ble.h"
#include "imu.h"

// Two strip buffers: one is drawn while the other is still going out over DMA.
alignas(4) static uint16_t strips[2][lcd::W * scene::STRIP_H];
static constexpr uint32_t FRAME_MS = 33;   // cap at about 30 fps
static uint32_t renderUs = 0, renderMaxUs = 0;   // drawing time (not waiting): last frame, worst frame

static void drawFrame() {
  uint32_t spent = 0;
  lcd::beginFrame();
  for (int y = 0, k = 0; y < lcd::H; y += scene::STRIP_H, k ^= 1) {
    lcd::acquire();                         // buffer k is free again
    uint32_t t0 = micros();
    scene::render(y, strips[k]);
    spent += micros() - t0;
    lcd::pushStrip(strips[k], scene::STRIP_H);
  }
  renderUs = spent;                         // the last strips finish in the background
  if (spent > renderMaxUs) renderMaxUs = spent;
  scene::frameDone();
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
  Serial.println("\r\nFishtank firmware v0.4 (dog garden, clock, DMA)");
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
  if (scene::needsFrame()) {
    drawFrame();
    ++frames;
  }

  if (start - statTime >= 10000) {
    Serial.printf("fps=%.1f render=%.1fms max=%.1fms spi=%dMHz free_heap=%u\r\n", frames * 1000.0f / (start - statTime),
                  renderUs / 1000.0f, renderMaxUs / 1000.0f, lcd::speed(), ESP.getFreeHeap());
    renderMaxUs = 0;
    statTime = start;
    frames = 0;
  }
  uint32_t spent = millis() - start;
  if (spent < FRAME_MS) delay(FRAME_MS - spent);
}
