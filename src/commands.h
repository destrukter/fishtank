// Text commands, shared by Bluetooth and the serial port.
//   feed [n]            drop n pellets (default 4)
//   bright <0-100>      backlight brightness
//   name <fish> <text>  rename fish 0-2
//   color <fish> <rrggbb>
//   size <fish> <24-100>
//   mode fish|dog|clock three fish, one white Shih Tzu, or the clock
//   clock <style>       digital, analog, neon, matrix or text
//   text <text>         custom text for the "text" clock style (max 40 bytes, UTF-8)
//   clockcolor <rrggbb>
//   overlay on|off      show the time behind the fish / the dog
//   sky auto|day|night  dog garden: follow the time of day (default), or force day / night
//   time <epoch> <min>  set the clock: unix seconds and the UTC offset in minutes (the app does this)
//   spi <20|26|40>      screen SPI clock in MHz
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
