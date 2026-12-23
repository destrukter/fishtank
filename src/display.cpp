#include "display.h"
#include <SPI.h>

namespace {
constexpr int PIN_MOSI = 23, PIN_SCLK = 18, PIN_DC = 2, PIN_RST = 4, PIN_BL = 5;
constexpr uint32_t SPI_HZ = 20000000;   // tested speed
constexpr uint8_t MADCTL = 0x40;        // MX: the cube mirrors the picture (CLAUDE.md, view 2)

void begin() { SPI.beginTransaction(SPISettings(SPI_HZ, MSBFIRST, SPI_MODE3)); }
void end() { SPI.endTransaction(); }
void cmd(uint8_t c) { digitalWrite(PIN_DC, LOW); SPI.write(c); digitalWrite(PIN_DC, HIGH); }

void window(int x, int y, int w, int h) {   // offsets are 0/0 in this orientation
  cmd(0x2A); SPI.write16(x); SPI.write16(x + w - 1);
  cmd(0x2B); SPI.write16(y); SPI.write16(y + h - 1);
  cmd(0x2C);
}
}  // namespace

namespace lcd {

void backlight(bool on) { digitalWrite(PIN_BL, on ? LOW : HIGH); }

void begin() {
  pinMode(PIN_DC, OUTPUT); pinMode(PIN_RST, OUTPUT); pinMode(PIN_BL, OUTPUT);
  backlight(false);
  SPI.begin(PIN_SCLK, -1, PIN_MOSI, -1);
  digitalWrite(PIN_RST, HIGH); delay(20);
  digitalWrite(PIN_RST, LOW);  delay(20);
  digitalWrite(PIN_RST, HIGH); delay(150);
  ::begin(); cmd(0x01); end(); delay(150);           // software reset
  ::begin(); cmd(0x11); end(); delay(150);           // sleep out
  ::begin();
  cmd(0x3A); SPI.write(0x55);                         // RGB565
  cmd(0x36); SPI.write(MADCTL);                       // set directly, no rotation presets
  cmd(0x21);                                          // inversion on (IPS)
  cmd(0x13);                                          // normal display mode
  window(0, 0, W, H);
  uint8_t black[2] = {0, 0};
  SPI.writePattern(black, 2, (uint32_t)W * H);
  cmd(0x29);                                          // display on
  end();
  delay(20);
}

void pushRows(int y, int rows, const uint16_t* px) {
  ::begin();
  window(0, y, W, rows);
  SPI.writeBytes(reinterpret_cast<const uint8_t*>(px), (size_t)W * rows * 2);
  end();
}

}  // namespace lcd
