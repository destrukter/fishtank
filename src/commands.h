// Text commands, shared by Bluetooth and the serial port.
//   feed [n]              pellets for the fish (default 4) or chicken wings for the dog (default 1)
//   mode fish|dog|clock|next
//   knock top|side|double simulate a knock on the tank
//   buy <species>         clown, angel, betta or koi (costs coins)
//   remove <fish>         take fish 0-2 (or its skeleton) out of the tank
//   piranha all|<fish>    the piranha eats all living fish, or one; pays their value in coins
//   starter               add the free starter fish (only one at a time)
//   trim                  cut the plants back
//   timer                 clock stopwatch: start / stop
//   game                  print the game JSON;  advance <hours> fast-forwards the game clock (testing)
//   name <fish> <text>    rename a fish;  color <fish> <rrggbb> recolors the starter fish
//   bright <0-100>        backlight brightness
//   clock <style>         digital, analog, neon, matrix or text
//   text <text>           custom text for the "text" clock style (max 40 bytes, UTF-8)
//   clockcolor <rrggbb>
//   overlay on|off        show the time behind the fish / the dog
//   sky auto|day|night    dog garden: follow the time of day (default), or force day / night
//   time <epoch> <min>    set the clock: unix seconds and the UTC offset in minutes (the app does this)
//   spi <20|26|40>        screen SPI clock in MHz
//   tap [g]               show or set the knock threshold in g
//   imu                   motion sensor readings
//   cal start|still|top|double|side|done|cancel|reset   knock calibration (the app guides it)
//   state                 print the state JSON
#pragma once
#include <Arduino.h>

namespace commands {
void begin();
String run(const char* line);   // returns "ok ..." or "err ..."
String stateJson();             // settings: {"v":3,"mode":"fish","clock":"digital",...,"msg":"..."}
String gameJson();              // the aquarium game: coins, day, fish (see aquarium::json)
void note(const String& msg);   // show a message in the app (e.g. what a knock did)
int brightness();
}
