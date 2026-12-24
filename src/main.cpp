// Fish tank firmware: animated scene, controlled over Bluetooth LE (PIN pairing) or serial.
#include <Arduino.h>
#include "display.h"
#include "scene.h"
#include "commands.h"
#include "ble.h"
#include "imu.h"

// Strips are drawn in pairs: this core draws the upper strip while core 0 (otherwise only busy with
// Bluetooth and the motion sensor) draws the lower one. Two pairs of buffers alternate, so one pair
// can still be going out over DMA while the next is drawn.
alignas(4) static uint16_t strips[4][lcd::W * scene::STRIP_H];
static constexpr uint32_t FRAME_MS = 33;   // cap at about 30 fps
static uint32_t renderUs = 0, renderMaxUs = 0;   // drawing time (not waiting): last frame, worst frame

static SemaphoreHandle_t workGo, workDone;
static volatile int workY, workBuf;

static void renderWorker(void*) {
  for (;;) {
    xSemaphoreTake(workGo, portMAX_DELAY);
    scene::render(workY, strips[workBuf]);
    xSemaphoreGive(workDone);
  }
}

static void startWorker() {
  workGo = xSemaphoreCreateBinary();
  workDone = xSemaphoreCreateBinary();
  xTaskCreatePinnedToCore(renderWorker, "render", 6144, nullptr, 1, nullptr, 0);
}

static void drawFrame() {
  uint32_t t0 = micros();
  scene::prepareFrame();
  lcd::beginFrame();
  for (int y = 0, pair = 0; y < lcd::H; y += 2 * scene::STRIP_H, pair ^= 1) {
    int a = pair * 2, b = a + 1;
    lcd::acquire(2);                        // the other pair may still be sending; this pair is free
    workY = y + scene::STRIP_H;
    workBuf = b;
    xSemaphoreGive(workGo);                 // core 0: lower strip
    scene::render(y, strips[a]);            // this core: upper strip
    xSemaphoreTake(workDone, portMAX_DELAY);
    lcd::pushStrip(strips[a], scene::STRIP_H);
    lcd::pushStrip(strips[b], scene::STRIP_H);
  }
  uint32_t spent = micros() - t0;           // the last strips finish in the background
  renderUs = spent;
  if (spent > renderMaxUs) renderMaxUs = spent;
  scene::frameDone();
}

static void handle(const char* line, const char* from) {
  String reply = commands::run(line);
  Serial.printf("%s> %s\r\n%s\r\n", from, line, reply.c_str());
  ble::publish(commands::stateJson());
  ble::publishGame(commands::gameJson());
}

// A knock did something: log it and tell the app.
static void knocked(const char* what, const String& reply) {
  Serial.printf("knock %s> %s\r\n", what, reply.c_str());
  commands::note(reply);
  ble::publish(commands::stateJson());
  ble::publishGame(commands::gameJson());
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
  Serial.println("\r\nFishtank firmware v0.6 (aquarium game, dog toys, knocks)");
  lcd::begin();
  scene::begin();
  scene::update(0);
  startWorker();
  drawFrame();                 // draw one frame before the light comes on
  commands::begin();           // sets the backlight
  if (!imu::begin()) Serial.println("imu: not found, taps disabled");
  ble::begin("Fishtank");
  ble::publish(commands::stateJson());
  ble::publishGame(commands::gameJson());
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
  switch (imu::nextEvent()) {   // knocks: top = feed / clock style, double top = next mode, side = per mode
    case imu::TAP: knocked("top", scene::knockTop()); break;
    case imu::DOUBLE_TAP: knocked("double", scene::nextMode()); break;
    case imu::SIDE_TAP: knocked("side", scene::knockSide()); break;
    default: break;
  }

  static const char* knockHealth = imu::health();   // tell the app when knocks stop or start working
  static int calSeen = -1;                          // calibration: show each recorded knock in the app
  if (imu::health() != knockHealth || imu::calProgress() != calSeen) {
    knockHealth = imu::health();
    calSeen = imu::calProgress();
    ble::publish(commands::stateJson());
  }

  scene::update(dt);
  if (scene::needsFrame()) {
    drawFrame();
    ++frames;
  }

  static uint32_t gameTime = start;   // the game changes slowly (hunger, age): refresh the app now and then
  if (start - gameTime >= 5000) { ble::publishGame(commands::gameJson()); gameTime = start; }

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
