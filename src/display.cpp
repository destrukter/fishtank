#include "display.h"
#include <driver/spi_master.h>
#include <driver/gpio.h>

namespace {
constexpr int PIN_MOSI = 23, PIN_SCLK = 18, PIN_DC = 2, PIN_RST = 4, PIN_BL = 5;
constexpr uint8_t MADCTL = 0x40;          // MX: the cube mirrors the picture (CLAUDE.md, view 2)
constexpr int BL_CHANNEL = 0, BL_BITS = 8;
constexpr int MAX_STRIP_BYTES = lcd::W * 40 * 2;

spi_device_handle_t dev = nullptr;
int mhz = 40;
spi_transaction_t trans[4];
int nextTrans = 0, inFlight = 0;

// DC is set right before each transaction starts: user = 0 command, 1 data.
void IRAM_ATTR preTransfer(spi_transaction_t* t) { gpio_set_level((gpio_num_t)PIN_DC, (int)(intptr_t)t->user); }

void addDevice() {
  spi_device_interface_config_t cfg = {};
  cfg.mode = 3;
  cfg.clock_speed_hz = mhz * 1000000;
  cfg.spics_io_num = -1;                  // no CS on this board
  cfg.queue_size = 4;
  cfg.pre_cb = preTransfer;
  cfg.flags = SPI_DEVICE_NO_DUMMY;
  ESP_ERROR_CHECK(spi_bus_add_device(VSPI_HOST, &cfg, &dev));
}

void send(bool data, const uint8_t* bytes, size_t n) {   // blocking, only when nothing is queued
  if (!n) return;
  spi_transaction_t t = {};
  t.length = n * 8;
  t.user = (void*)(intptr_t)(data ? 1 : 0);
  if (n <= 4) { t.flags = SPI_TRANS_USE_TXDATA; memcpy(t.tx_data, bytes, n); }
  else t.tx_buffer = bytes;
  spi_device_polling_transmit(dev, &t);
}
void cmd(uint8_t c) { send(false, &c, 1); }
void data(std::initializer_list<uint8_t> d) { send(true, d.begin(), d.size()); }
}  // namespace

namespace lcd {

void brightness(int percent) {
  percent = constrain(percent, 0, 100);
  int duty = (percent * 255 + 50) / 100;
  ledcWrite(BL_CHANNEL, 255 - duty);      // active LOW: full duty = dark
}

void begin() {
  pinMode(PIN_DC, OUTPUT); pinMode(PIN_RST, OUTPUT);
  ledcSetup(BL_CHANNEL, 5000, BL_BITS);
  ledcAttachPin(PIN_BL, BL_CHANNEL);
  brightness(0);

  spi_bus_config_t bus = {};
  bus.mosi_io_num = PIN_MOSI;
  bus.miso_io_num = -1;
  bus.sclk_io_num = PIN_SCLK;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = MAX_STRIP_BYTES;
  ESP_ERROR_CHECK(spi_bus_initialize(VSPI_HOST, &bus, SPI_DMA_CH_AUTO));
  addDevice();

  digitalWrite(PIN_RST, HIGH); delay(20);
  digitalWrite(PIN_RST, LOW);  delay(20);
  digitalWrite(PIN_RST, HIGH); delay(150);
  cmd(0x01); delay(150);                  // software reset
  cmd(0x11); delay(150);                  // sleep out
  cmd(0x3A); data({0x55});                // RGB565
  cmd(0x36); data({MADCTL});              // set directly, no rotation presets
  cmd(0x21);                              // inversion on (IPS)
  cmd(0x13);                              // normal display mode
  // clear to black
  static uint16_t black[W * 10];
  memset(black, 0, sizeof black);
  beginFrame();
  for (int y = 0; y < H; y += 10) { acquire(0); pushStrip(black, 10); }
  finish();
  cmd(0x29);                              // display on
  delay(20);
}

bool setSpeed(int m) {
  if (m != 20 && m != 26 && m != 40) return false;
  finish();
  spi_bus_remove_device(dev);
  mhz = m;
  addDevice();
  return true;
}
int speed() { return mhz; }

void beginFrame() {
  finish();
  cmd(0x2A); data({0, 0, 0, W - 1});      // columns 0..239 (offset 0 in this orientation)
  cmd(0x2B); data({0, 0, 0, H - 1});      // rows 0..239
  cmd(0x2C);                              // memory write: the strips follow
}

void acquire(int maxInFlight) {
  while (inFlight > maxInFlight) {
    spi_transaction_t* done;
    spi_device_get_trans_result(dev, &done, portMAX_DELAY);
    --inFlight;
  }
}

void pushStrip(const uint16_t* px, int rows) {
  spi_transaction_t& t = trans[nextTrans];
  nextTrans = (nextTrans + 1) & 3;
  t = {};
  t.length = W * rows * 16;
  t.tx_buffer = px;
  t.user = (void*)1;
  ESP_ERROR_CHECK(spi_device_queue_trans(dev, &t, portMAX_DELAY));
  ++inFlight;
}

void finish() {
  while (inFlight > 0) {
    spi_transaction_t* done;
    spi_device_get_trans_result(dev, &done, portMAX_DELAY);
    --inFlight;
  }
}

}  // namespace lcd
