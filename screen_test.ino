// Fish tank screen test: ESP32-PICO-D4 + ST7789 240x240 (HoloCubic wiring)
#include <Arduino.h>
#include <SPI.h>

const int PIN_MOSI = 23, PIN_SCLK = 18, PIN_DC = 2, PIN_RST = 4, PIN_BL = 5;

const uint16_t BLACK = 0x0000, WHITE = 0xFFFF, RED = 0xF800, GREEN = 0x07E0,
               BLUE = 0x001F, YELLOW = 0xFFE0;

int  view = 0;               // 0-7: every rotation and mirror combination
bool inverted = true;        // IPS panels normally need inversion
bool bgr = false;
bool backlightLow = true;    // HoloCubic backlight is on when the pin is LOW
bool mode3 = true;           // SPI mode 3 or 0

void begin()  { SPI.beginTransaction(SPISettings(20000000, MSBFIRST, mode3 ? SPI_MODE3 : SPI_MODE0)); }
void finish() { SPI.endTransaction(); }

void cmd(uint8_t c) { digitalWrite(PIN_DC, LOW); SPI.write(c); digitalWrite(PIN_DC, HIGH); }

void rect(int x, int y, int w, int h, uint16_t color) {
  // The panel shows 240 of the controller's 320 rows, so flipped views need an offset.
  int ox = 0, oy = 0;
  if (view & 4) { if (view & 1) ox = 80; else oy = 80; }
  begin();
  cmd(0x2A); SPI.write16(x + ox); SPI.write16(x + ox + w - 1);
  cmd(0x2B); SPI.write16(y + oy); SPI.write16(y + oy + h - 1);
  cmd(0x2C);
  uint8_t px[2] = { uint8_t(color >> 8), uint8_t(color) };
  SPI.writePattern(px, 2, (uint32_t)w * h);
  finish();
}

void draw() {
  begin();
  cmd(0x36);                                   // orientation: bit0=swap, bit1=mirror X, bit2=mirror Y
  SPI.write(((view & 1) ? 0x20 : 0) | ((view & 2) ? 0x40 : 0) | ((view & 4) ? 0x80 : 0) | (bgr ? 0x08 : 0));
  cmd(inverted ? 0x21 : 0x20);
  finish();
  rect(0, 0, 240, 240, WHITE);                 // thin white frame
  rect(2, 2, 236, 236, BLACK);
  rect(10, 10, 45, 45, RED);                   // top left
  rect(185, 10, 45, 45, GREEN);                // top right
  rect(10, 185, 45, 45, BLUE);                 // bottom left
  rect(185, 185, 45, 45, YELLOW);              // bottom right
  rect(90, 70, 18, 100, WHITE);                // letter F
  rect(90, 70, 65, 18, WHITE);
  rect(90, 110, 48, 18, WHITE);
}

void initScreen() {
  digitalWrite(PIN_RST, HIGH); delay(20);
  digitalWrite(PIN_RST, LOW);  delay(20);
  digitalWrite(PIN_RST, HIGH); delay(150);
  begin(); cmd(0x01); finish(); delay(150);    // software reset
  begin(); cmd(0x11); finish(); delay(150);    // wake up
  begin(); cmd(0x3A); SPI.write(0x55);         // 16-bit color
  cmd(0x13); cmd(0x29); finish(); delay(20);   // display on
  draw();
}

void backlight() { digitalWrite(PIN_BL, backlightLow ? LOW : HIGH); }

void report() {
  Serial.printf("view=%d invert=%d bgr=%d backlight=%s spi=%d\r\n",
                view, inverted, bgr, backlightLow ? "LOW" : "HIGH", mode3 ? 3 : 0);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_DC, OUTPUT); pinMode(PIN_RST, OUTPUT); pinMode(PIN_BL, OUTPUT);
  backlight();
  SPI.begin(PIN_SCLK, -1, PIN_MOSI, -1);
  initScreen();
  Serial.println("\r\nScreen test. Keys: r=next view  i=invert  c=color order  b=backlight  m=SPI mode");
  report();
}

void loop() {
  if (!Serial.available()) { delay(10); return; }
  switch (Serial.read()) {
    case 'r': view = (view + 1) % 8; draw(); break;
    case 'i': inverted = !inverted; draw(); break;
    case 'c': bgr = !bgr; draw(); break;
    case 'b': backlightLow = !backlightLow; backlight(); break;
    case 'm': mode3 = !mode3; initScreen(); break;
    default: return;
  }
  report();
}
