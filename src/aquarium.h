// Fish mode: a small aquarium game.
// - A game day is 12 hours of running time (the tank is usually off at night; off time is paused).
// - Up to 3 fish, at most one free starter fish. A new starter appears when the tank is empty.
// - A fish must eat at least once per game day. From 3/4 of a day it sinks near the ground with
//   closed eyes; after a full day it dies and stays as a skeleton until removed in the app.
// - Fish are worth coins: their species' starting value + days of age x daily rate. A piranha from the
//   app eats one fish or all living fish and pays out their value. Coins buy prettier species.
// - The plants grow every game day; a tap on the side trims them.
#pragma once
#include <Arduino.h>

namespace aquarium {
constexpr int MAX_FISH = 3, FISH_NAME_LEN = 15;
constexpr uint32_t DAY_SECONDS = 12 * 3600;

struct Species {
  const char* key;
  const char* name;
  int price;        // coins; 0 = the free starter
  int startValue;   // worth when 0 days old
  int perDay;       // value gained per game day
};
constexpr int NSPECIES = 5;
extern const Species SPECIES[NSPECIES];

void begin();                    // loads the saved game
void update(float dt);
void draw();                     // into the current gfx strip
void tick(float dt);             // game clock only (also runs while another mode is shown)

int feed(int n);                 // drop pellets
void trim();                     // cut the plants back
void startle();                  // fish dart away
String buy(const char* speciesKey);
String removeFish(int i);        // e.g. a skeleton, to make room
String piranha(int target);      // -1 = all living fish
String addStarter();
String rename(int i, const char* name);
String recolor(int i, uint32_t rgb);   // the starter fish only
String advance(float hours);           // test helper: fast-forward the game clock

String json();                   // game state for the app
void saveNow();
}
