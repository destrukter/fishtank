// Minimal ST7789 driver for the tank's 240x240 screen (no CS line, write-only).
#pragma once
#include <Arduino.h>

namespace lcd {
constexpr int W = 240, H = 240;

void begin();                    // reset, init, MADCTL 0x40 (view through the cube), screen black
void brightness(int percent);    // 0-100, PWM on GPIO 5 (active LOW)
// Send a full-width block of rows. Pixels are RGB565, already byte-swapped (big-endian in memory).
void pushRows(int y, int rows, const uint16_t* px);
}
