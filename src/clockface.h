// Clock mode: the time in one of several styles, or a custom text. Also the small background clock
// shown behind the fish or the dog.
#pragma once
#include <Arduino.h>
#include <time.h>

namespace clockface {
enum Style { S_DIGITAL, S_ANALOG, S_NEON, S_MATRIX, S_TEXT, S_NSTYLE };
constexpr int TEXT_MAX = 40;   // bytes (UTF-8)

const char* styleName(Style s);
bool parseStyle(const char* name, Style& out);

void setStyle(Style s);
Style style();
void setText(const char* utf8);
const char* text();
void setColor(uint32_t rgb);
uint32_t color();

// The ESP32 has no battery clock: the phone app sends the time on every connect.
void setTime(time_t epochUtc, int offsetMinutes);
bool timeValid();
bool localMinutes(float& minutesSinceMidnight);   // false until the time is set

void draw(float now);          // full-screen clock in the current style
// The full-screen clock only changes once a second: the screen keeps its picture in between.
bool needsRedraw();
void drawn();                  // call after a full frame was sent
void invalidate();             // force a redraw (mode switch)
bool timerToggle();            // stopwatch: start, or stop and show the result; true = now running
void timerClose();             // hide a stopped result
const char* timerStatus();     // "off", "running" or "stopped"
void drawOverlay(bool onSky = false);   // big dim HH:MM behind the animals; onSky: brighter, shadowed
void prepare();                // before each frame, single-threaded: text layout, overlay cache
}
