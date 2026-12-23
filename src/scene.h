// The aquarium: fish, seaweed, bubbles and food, rendered in horizontal strips.
#pragma once
#include <Arduino.h>

namespace scene {
constexpr int STRIP_H = 20;   // rows per strip: 240 x 20 x 2 bytes = 9.6 KB buffer
constexpr int FISH_NAME_MAX = 15;
constexpr int FISH_SIZE_MIN = 24, FISH_SIZE_MAX = 100;   // fish length in pixels

enum Mode { FISH, DOG };   // three fish, or one white Shih Tzu

void begin();
void setMode(Mode m);
Mode getMode();
void tap();                   // single knock: fish dart away, the dog hops
void update(float dt);        // advance the animation by dt seconds
// Draw rows [y0, y0 + STRIP_H) into buf (lcd::W * STRIP_H pixels, byte-swapped RGB565).
void render(int y0, uint16_t* buf);

int feed(int n);              // drop up to n pellets; returns how many were dropped

int fishCount();
const char* fishName(int i);
uint32_t fishColor(int i);    // 0xRRGGBB
int fishSize(int i);
void setFishName(int i, const char* name);
void setFishColor(int i, uint32_t rgb);
void setFishSize(int i, int len);
}
