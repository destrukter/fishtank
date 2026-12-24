#include "commands.h"
#include "display.h"
#include "scene.h"
#include "imu.h"
#include "clockface.h"

namespace {
int bright = 80;
String lastMsg = "ready";

// Parse a fish index from the token; returns -1 if invalid.
int fishIndex(const char* tok) {
  if (!tok || !isdigit((unsigned char)tok[0]) || tok[1]) return -1;
  int i = tok[0] - '0';
  return i < scene::fishCount() ? i : -1;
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
    int n = 4;
    if (a && !parseInt(a, 1, 10, n)) return "err feed: count 1-10";
    return "ok dropped " + String(scene::feed(n));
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
    if (i < 0) return "err name: fish 0-" + String(scene::fishCount() - 1);
    if (!rest || !*rest) return "err name: missing text";
    if (strlen(rest) > (size_t)scene::FISH_NAME_MAX) return "err name: max " + String(scene::FISH_NAME_MAX) + " chars";
    scene::setFishName(i, rest);
    return "ok name " + String(i);
  }
  if (!strcmp(cmd, "color")) {
    int i = fishIndex(strtok_r(nullptr, " ", &save));
    char* hex = strtok_r(nullptr, " ", &save);
    if (i < 0) return "err color: fish 0-" + String(scene::fishCount() - 1);
    char* end;
    if (!hex || strlen(hex) != 6) return "err color: rrggbb";
    uint32_t rgb = strtoul(hex, &end, 16);
    if (*end) return "err color: rrggbb";
    scene::setFishColor(i, rgb);
    return "ok color " + String(i);
  }
  if (!strcmp(cmd, "size")) {
    int i = fishIndex(strtok_r(nullptr, " ", &save)), v;
    if (i < 0) return "err size: fish 0-" + String(scene::fishCount() - 1);
    if (!parseInt(strtok_r(nullptr, " ", &save), scene::FISH_SIZE_MIN, scene::FISH_SIZE_MAX, v))
      return "err size: " + String(scene::FISH_SIZE_MIN) + "-" + String(scene::FISH_SIZE_MAX);
    scene::setFishSize(i, v);
    return "ok size " + String(i);
  }
  if (!strcmp(cmd, "mode")) {
    char* m = strtok_r(nullptr, " ", &save);
    if (m && !strcmp(m, "fish")) scene::setMode(scene::FISH);
    else if (m && !strcmp(m, "dog")) scene::setMode(scene::DOG);
    else if (m && !strcmp(m, "clock")) scene::setMode(scene::CLOCK);
    else return "err mode: fish, dog or clock";
    return String("ok mode ") + m;
  }
  if (!strcmp(cmd, "tap")) {
    char* a = strtok_r(nullptr, " ", &save);
    if (!a) { scene::tap(); return "ok tap"; }   // simulate a knock
    float g = strtof(a, nullptr);
    if (g < 0.05f || g > 3.0f) return "err tap: threshold 0.05-3.0 g";
    imu::setThreshold(g);
    return "ok tap threshold " + String(g, 2);
  }
  if (!strcmp(cmd, "imu")) return "ok " + imu::status();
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
  if (!strcmp(cmd, "state")) return "ok " + commands::stateJson();
  if (!strcmp(cmd, "help")) return "ok commands: feed [n], bright <0-100>, mode fish|dog|clock, clock <style>, text <t>, clockcolor <rrggbb>, overlay on|off, time <epoch> <offset>, name/color/size <i> ..., tap [g], imu, spi <MHz>, state";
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
  if (strncmp(line, "state", 5) && strncmp(line, "imu", 3) && strncmp(line, "help", 4) && strncmp(line, "time", 4) && strncmp(line, "prof", 4))
    lastMsg = reply;
  return reply;
}

String stateJson() {
  static const char* const MODES[] = {"fish", "dog", "clock"};
  char ccol[7];
  snprintf(ccol, sizeof ccol, "%06x", (unsigned)clockface::color());
  String s = "{\"v\":2,\"mode\":\"" + String(MODES[scene::getMode()]) +
             "\",\"clock\":\"" + clockface::styleName(clockface::style()) +
             "\",\"text\":\"" + jsonEscape(clockface::text()) + "\",\"ccolor\":\"" + ccol +
             "\",\"sky\":\"" + scene::getSky() +
             "\",\"overlay\":" + (scene::getOverlay() ? "true" : "false") +
             ",\"timeset\":" + (clockface::timeValid() ? "true" : "false") +
             "\",\"imu\":" + String(imu::present() ? "true" : "false") + ",\"bright\":" + String(bright) + ",\"msg\":\"" + jsonEscape(lastMsg.substring(0, 48).c_str()) + "\",\"fish\":[";
  for (int i = 0; i < scene::fishCount(); ++i) {
    char col[7];
    snprintf(col, sizeof col, "%06x", (unsigned)scene::fishColor(i));
    if (i) s += ',';
    s += "{\"name\":\"" + jsonEscape(scene::fishName(i)) + "\",\"color\":\"" + col +
         "\",\"size\":" + String(scene::fishSize(i)) + "}";
  }
  return s + "]}";
}

}  // namespace commands
