// The scene: the aquarium game, the dog in its garden, or the clock, rendered in horizontal strips.
#pragma once
#include <Arduino.h>
#include "gfx.h"

namespace scene {
constexpr int STRIP_H = gfx::STRIP_H;

enum Mode { FISH, DOG, CLOCK };   // the aquarium game, one white Shih Tzu, or the clock

void begin();
void setMode(Mode m);
Mode getMode();
void setOverlay(bool on);     // show the time behind the fish / the dog
bool getOverlay();
bool setSky(const char* mode);   // dog garden: "auto" (follows the time), "day" or "night"
const char* getSky();
String knockTop();            // single knock on top: feed (fish, dog) or next clock style
String knockSide();           // knock on a side: trim the plants, throw the ball, start/stop the timer
String nextMode();            // double knock on top: fish -> dog -> clock -> fish
const char* modeName(Mode m);
void update(float dt);        // advance the animation by dt seconds
bool needsFrame();            // false while the clock shows the same second
void frameDone();
String profile();             // time each part of the current mode, one core
void prepareFrame();          // single-threaded, before the strips of a frame are drawn
// Draw rows [y0, y0 + STRIP_H) into buf (lcd::W * STRIP_H pixels, byte-swapped RGB565).
// Safe to call from both cores at once for different strips.
void render(int y0, uint16_t* buf);

String feed(int n);           // pellets for the fish, chicken wings for the dog
}
