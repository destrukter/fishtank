// Motion sensor (stock firmware used an MPU6050 on I2C SDA 32 / SCL 33) and tap detection.
#pragma once
#include <Arduino.h>

namespace imu {
enum Event { NONE, TAP, DOUBLE_TAP, SIDE_TAP };   // TAP / DOUBLE_TAP = on top

bool begin();                 // scans the bus, logs what it finds; false if no sensor
bool present();
const char* health();          // "ok", "moving" (knocks ignored), "error" (not answering) or "none"
Event nextEvent();            // non-blocking, called from loop()
void setThreshold(float g);   // tap sensitivity: peak of the gravity-free acceleration, in g
float threshold();
String status();

// Knock calibration, driven by the app: start, then steps "still", "top", "double", "side", then finish.
void calStart();
bool calSetStep(const char* step);   // also redoes a step
String calFinish();                  // analyse, apply and save; "ok ..." or "err ..."
void calCancel();
String calResetDefaults();
String calJson();                    // "step","calN":n  (for the state JSON)
int calProgress();                   // changes whenever a knock was recorded or the step changed
const String& calSummary();          // result of the last calibration              // one line: accel, tilt, threshold
}
