#include "commands.h"
#include "display.h"
#include "scene.h"
#include "imu.h"
#include "clockface.h"
#include "aquarium.h"

namespace {
int bright = 80;
String lastMsg = "ready";

// Parse a fish slot 0-2 from the token; returns -1 if invalid.
int fishIndex(const char* tok) {
  if (!tok || !isdigit((unsigned char)tok[0]) || tok[1]) return -1;
  int i = tok[0] - '0';
  return i < aquarium::MAX_FISH ? i : -1;
}

bool parseInt(const char* tok, int lo, int hi, int& out) {
  if (!tok || !*tok) return false;
  char* end;
  long v = strtol(tok, &end, 10);
  if (*end || v < lo || v > hi) return false;
  out = (int)v;
  return true;
}

String jsonEscape(const char* s) {
  String o;
  for (; *s; ++s) {
    unsigned char c = *s;
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 0x20) o += ' ';
    else o += (char)c;
  }
  return o;
}

String exec(char* line) {
  char* save;
  char* cmd = strtok_r(line, " ", &save);
  if (!cmd) return "err empty";

  if (!strcmp(cmd, "feed")) {
    char* a = strtok_r(nullptr, " ", &save);
    int n = scene::getMode() == scene::DOG ? 1 : 4;
    if (a && !parseInt(a, 1, 10, n)) return "err feed: count 1-10";
    return scene::feed(n);
  }
  if (!strcmp(cmd, "bright")) {
    int v;
    if (!parseInt(strtok_r(nullptr, " ", &save), 0, 100, v)) return "err bright: 0-100";
    bright = v;
    lcd::brightness(bright);
    return "ok bright " + String(bright);
  }
  if (!strcmp(cmd, "name")) {
    int i = fishIndex(strtok_r(nullptr, " ", &save));
    char* rest = save;                       // everything after the index
    while (rest && *rest == ' ') ++rest;
    if (i < 0) return "err name: fish 0-2";
    if (!rest || !*rest) return "err name: missing text";
    if (strlen(rest) > (size_t)aquarium::FISH_NAME_LEN) return "err name: max " + String(aquarium::FISH_NAME_LEN) + " chars";
    return aquarium::rename(i, rest);
  }
  if (!strcmp(cmd, "color")) {
    int i = fishIndex(strtok_r(nullptr, " ", &save));
    char* hex = strtok_r(nullptr, " ", &save);
    if (i < 0) return "err color: fish 0-2";
    char* end;
    if (!hex || strlen(hex) != 6) return "err color: rrggbb";
    uint32_t rgb = strtoul(hex, &end, 16);
    if (*end) return "err color: rrggbb";
    return aquarium::recolor(i, rgb);
  }
  // ---- the aquarium game ----
  if (!strcmp(cmd, "buy")) {
    char* a = strtok_r(nullptr, " ", &save);
    return aquarium::buy(a ? a : "");
  }
  if (!strcmp(cmd, "remove")) {
    int i = fishIndex(strtok_r(nullptr, " ", &save));
    if (i < 0) return "err remove: fish 0-2";
    return aquarium::removeFish(i);
  }
  if (!strcmp(cmd, "piranha")) {   // piranha all | piranha <fish>
    char* a = strtok_r(nullptr, " ", &save);
    if (!a || !strcmp(a, "all")) return aquarium::piranha(-1);
    int i = fishIndex(a);
    if (i < 0) return "err piranha: all or fish 0-2";
    return aquarium::piranha(i);
  }
  if (!strcmp(cmd, "starter")) return aquarium::addStarter();
  if (!strcmp(cmd, "trim")) { aquarium::trim(); return "ok plants trimmed"; }
  if (!strcmp(cmd, "game")) return "ok " + aquarium::json();
  if (!strcmp(cmd, "advance")) {   // test helper: advance <hours>
    char* a = strtok_r(nullptr, " ", &save);
    float h = a ? strtof(a, nullptr) : 0;
    if (h <= 0 || h > 48) return "err advance: hours 0-48";
    return aquarium::advance(h);
  }
  // ---- knocks, without knocking ----
  if (!strcmp(cmd, "knock")) {   // knock top | side | double
    char* a = strtok_r(nullptr, " ", &save);
    if (a && !strcmp(a, "top")) return scene::knockTop();
    if (a && !strcmp(a, "side")) return scene::knockSide();
    if (a && !strcmp(a, "double")) return scene::nextMode();
    return "err knock: top, side or double";
  }
  if (!strcmp(cmd, "mode")) {
    char* m = strtok_r(nullptr, " ", &save);
    if (m && !strcmp(m, "fish")) scene::setMode(scene::FISH);
    else if (m && !strcmp(m, "dog")) scene::setMode(scene::DOG);
    else if (m && !strcmp(m, "clock")) scene::setMode(scene::CLOCK);
    else if (m && !strcmp(m, "next")) return scene::nextMode();
    else return "err mode: fish, dog, clock or next";
    return String("ok mode ") + m;
  }
  if (!strcmp(cmd, "tap")) {
    char* a = strtok_r(nullptr, " ", &save);
    if (!a) return "ok threshold " + String(imu::threshold(), 2);
    float g = strtof(a, nullptr);
    if (g < 0.05f || g > 3.0f) return "err tap: threshold 0.05-3.0 g";
    imu::setThreshold(g);
    return "ok tap threshold " + String(g, 2);
  }
  if (!strcmp(cmd, "imu")) return "ok " + imu::status();
  if (!strcmp(cmd, "cal")) {   // knock calibration: cal start | still | top | double | side | done | cancel | reset
    char* a = strtok_r(nullptr, " ", &save);
    if (!a) return "err cal: start, still, top, double, side, done, cancel or reset";
    if (!strcmp(a, "start")) { imu::calStart(); return "ok calibration: keep the tank still"; }
    if (!strcmp(a, "done")) return imu::calFinish();
    if (!strcmp(a, "cancel")) { imu::calCancel(); return "ok calibration cancelled"; }
    if (!strcmp(a, "reset")) return imu::calResetDefaults();
    if (imu::calSetStep(a)) return String("ok calibration step ") + a;
    return "err cal: start, still, top, double, side, done, cancel or reset";
  }
  if (!strcmp(cmd, "prof")) return "ok " + scene::profile();
  if (!strcmp(cmd, "clock")) {
    char* a = strtok_r(nullptr, " ", &save);
    clockface::Style st;
    if (!a || !clockface::parseStyle(a, st)) return "err clock: digital, analog, neon, matrix or text";
    clockface::setStyle(st);
    return String("ok clock ") + a;
  }
  if (!strcmp(cmd, "text")) {
    char* rest = save;
    while (rest && *rest == ' ') ++rest;
    if (!rest || !*rest) return "err text: missing text";
    if (strlen(rest) > (size_t)clockface::TEXT_MAX) return "err text: max " + String(clockface::TEXT_MAX) + " bytes";
    clockface::setText(rest);
    return "ok text";
  }
  if (!strcmp(cmd, "clockcolor")) {
    char* hex = strtok_r(nullptr, " ", &save);
    char* end;
    if (!hex || strlen(hex) != 6) return "err clockcolor: rrggbb";
    uint32_t rgb = strtoul(hex, &end, 16);
    if (*end) return "err clockcolor: rrggbb";
    clockface::setColor(rgb);
    return "ok clockcolor";
  }
  if (!strcmp(cmd, "sky")) {
    char* a = strtok_r(nullptr, " ", &save);
    if (!a || !scene::setSky(a)) return "err sky: auto, day or night";
    return String("ok sky ") + a;
  }
  if (!strcmp(cmd, "overlay")) {
    char* a = strtok_r(nullptr, " ", &save);
    if (a && !strcmp(a, "on")) scene::setOverlay(true);
    else if (a && !strcmp(a, "off")) scene::setOverlay(false);
    else return "err overlay: on or off";
    return String("ok overlay ") + a;
  }
  if (!strcmp(cmd, "time")) {   // time <unix seconds> <offset from UTC in minutes>
    char* a = strtok_r(nullptr, " ", &save);
    char* b = strtok_r(nullptr, " ", &save);
    char* end;
    long long epoch = a ? strtoll(a, &end, 10) : 0;
    if (!a || *end || epoch < 1700000000LL) return "err time: <unix seconds> <utc offset minutes>";
    int off = 0;
    if (b && !parseInt(b, -840, 840, off)) return "err time: offset -840..840";
    clockface::setTime((time_t)epoch, off);
    return "ok time";
  }
  if (!strcmp(cmd, "spi")) {
    int m;
    if (!parseInt(strtok_r(nullptr, " ", &save), 20, 40, m) || !lcd::setSpeed(m)) return "err spi: 20, 26 or 40";
    return "ok spi " + String(m) + " MHz";
  }
  if (!strcmp(cmd, "timer")) return clockface::timerToggle() ? "ok timer started" : "ok timer stopped";
  if (!strcmp(cmd, "state")) return "ok " + commands::stateJson();
  if (!strcmp(cmd, "help"))
    return "ok commands: feed [n], mode fish|dog|clock|next, knock top|side|double, buy <species>, remove <i>, "
           "piranha all|<i>, starter, trim, timer, game, advance <h>, name/color <i> ..., cal ..., bright, clock <style>, "
           "text, clockcolor, overlay, sky, time, tap [g], imu, prof, spi, state";
  return "err unknown command";
}
}  // namespace

namespace commands {

void begin() { lcd::brightness(bright); }

int brightness() { return bright; }

String run(const char* input) {
  char line[129];
  strncpy(line, input, sizeof line - 1);
  line[sizeof line - 1] = 0;
  // trim trailing whitespace / newlines
  for (int n = strlen(line); n > 0 && isspace((unsigned char)line[n - 1]); --n) line[n - 1] = 0;
  String reply = exec(line);
  if (strncmp(line, "state", 5) && strncmp(line, "imu", 3) && strncmp(line, "help", 4) && strncmp(line, "time", 4) && strncmp(line, "prof", 4) && strncmp(line, "game", 4))
    lastMsg = reply;
  return reply;
}

String stateJson() {
  char ccol[7];
  snprintf(ccol, sizeof ccol, "%06x", (unsigned)clockface::color());
  return "{\"v\":3,\"mode\":\"" + String(scene::modeName(scene::getMode())) +
         "\",\"clock\":\"" + clockface::styleName(clockface::style()) +
         "\",\"text\":\"" + jsonEscape(clockface::text()) + "\",\"ccolor\":\"" + ccol +
         "\",\"sky\":\"" + scene::getSky() +
         "\",\"overlay\":" + (scene::getOverlay() ? "true" : "false") +
         ",\"timeset\":" + (clockface::timeValid() ? "true" : "false") +
         ",\"timer\":\"" + clockface::timerStatus() +
         "\",\"imu\":" + (imu::present() ? "true" : "false") + ",\"knock\":\"" + imu::health() + "\"" + ",\"tapg\":" + String(imu::threshold(), 2) + ",\"cal\":" + imu::calJson() +
         ",\"calres\":\"" + jsonEscape(imu::calSummary().c_str()) + "\"" +
         ",\"bright\":" + String(bright) + ",\"msg\":\"" + jsonEscape(lastMsg.substring(0, 48).c_str()) + "\"}";
}

String gameJson() { return aquarium::json(); }

void note(const String& msg) { lastMsg = msg; }

}  // namespace commands
