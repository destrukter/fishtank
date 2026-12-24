// ST7789 driver for the tank's 240x240 screen (no CS line, write-only), DMA transfers.
#pragma once
#include <Arduino.h>

namespace lcd {
constexpr int W = 240, H = 240;

void begin();                    // reset, init, MADCTL 0x40 (view through the cube), screen black
void brightness(int percent);    // 0-100, PWM on GPIO 5 (active LOW)
bool setSpeed(int mhz);          // SPI clock: 20, 26 or 40 MHz
int speed();

// Frame streaming: beginFrame() sets the full-screen window, then the strips follow top to bottom.
// pushStrip() queues the transfer and returns at once; the buffer must stay untouched until
// acquire() has been called for it again (two buffers ping-pong).
void beginFrame();
void acquire();                  // wait until at most one strip is still being sent
void pushStrip(const uint16_t* px, int rows);   // byte-swapped RGB565, full width
void finish();                   // wait for every queued strip
}
