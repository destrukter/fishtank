// Text commands, shared by Bluetooth and the serial port.
//   feed [n]            drop n pellets (default 4)
//   bright <0-100>      backlight brightness
//   name <fish> <text>  rename fish 0-2
//   color <fish> <rrggbb>
//   size <fish> <24-100>
//   mode fish|dog       three fish, or one white Shih Tzu
//   tap                 simulate a knock;  tap <g> sets the tap threshold
//   imu                 motion sensor readings
//   state               print the state JSON
#pragma once
#include <Arduino.h>

namespace commands {
void begin();
String run(const char* line);   // returns "ok ..." or "err ..."
String stateJson();             // {"v":1,"mode":"fish","imu":true,"bright":80,"msg":"...","fish":[{"name":..,"color":"rrggbb","size":72}]}
int brightness();
}
