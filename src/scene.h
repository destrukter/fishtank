// The aquarium: fish, seaweed, bubbles and food, rendered in horizontal strips.
#pragma once
#include <Arduino.h>
#include "gfx.h"

namespace scene {
constexpr int STRIP_H = gfx::STRIP_H;
constexpr int FISH_NAME_MAX = 15;
constexpr int FISH_SIZE_MIN = 24, FISH_SIZE_MAX = 100;   // fish length in pixels

enum Mode { FISH, DOG, CLOCK };   // three fish, one white Shih Tzu, or the clock

void begin();
void setMode(Mode m);
Mode getMode();
void setOverlay(bool on);     // show the time behind the fish / the dog
bool getOverlay();
bool setSky(const char* mode);   // dog garden: "auto" (follows the time), "day" or "night"
const char* getSky();
void tap();                   // single knock: fish dart away, the dog hops
void update(float dt);        // advance the animation by dt seconds
bool needsFrame();            // false while the clock shows the same second
void frameDone();
String profile();             // time each part of the current mode, one core
void prepareFrame();          // single-threaded, before the strips of a frame are drawn
// Draw rows [y0, y0 + STRIP_H) into buf (lcd::W * STRIP_H pixels, byte-swapped RGB565).
// Safe to call from both cores at once for different strips.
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
