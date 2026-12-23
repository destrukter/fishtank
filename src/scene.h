// The aquarium: fish, seaweed and bubbles, rendered in horizontal strips.
#pragma once
#include <Arduino.h>

namespace scene {
constexpr int STRIP_H = 20;   // rows per strip: 240 x 20 x 2 bytes = 9.6 KB buffer

void begin();
void update(float dt);        // advance the animation by dt seconds
// Draw rows [y0, y0 + STRIP_H) into buf (lcd::W * STRIP_H pixels, byte-swapped RGB565).
void render(int y0, uint16_t* buf);
}
