// 360-degree servo calibration on PIN_SERVO (GPIO13). Starts at the stop pulse.
// Serial commands (115200, end with newline):
//   u<us>   hold this pulse width, e.g. u1500 (find the value where it stops)
//   o<ms>   spin the "open" way for ms, then stop
//   c<ms>   spin the "close" way for ms, then stop
//   v<us>   speed offset from stop used by o/c, e.g. v200
// Build with: pio run -e servo -t upload
#include <Arduino.h>
#include <ESP32Servo.h>
#include "config.h"

Servo servo;
int stopUs = 1500;
int speedUs = 200;

void spin(int dir, int ms) {
  servo.writeMicroseconds(stopUs + dir * speedUs);
  delay(ms);
  servo.writeMicroseconds(stopUs);
  Serial.printf("spun %s %d ms at %d us, stopped at %d us\n", dir > 0 ? "open" : "close", ms, stopUs + dir * speedUs,
                stopUs);
}

void setup() {
  Serial.begin(115200);
  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, 500, 2500);
  servo.writeMicroseconds(stopUs);
  Serial.printf("servo360 calibration ready, holding stop %d us\n", stopUs);
}

void loop() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() < 2) return;
  int n = cmd.substring(1).toInt();
  switch (cmd[0]) {
    case 'u': stopUs = n; servo.writeMicroseconds(n); Serial.printf("holding %d us\n", n); break;
    case 'v': speedUs = n; Serial.printf("speed offset %d us\n", n); break;
    case 'o': spin(+1, n); break;
    case 'c': spin(-1, n); break;
    case 'm': {  // m<pin>: measure the servo pulse looped back into an input pin (jumper D26 -> pin)
      pinMode(n, INPUT);
      unsigned long hi = pulseIn(n, HIGH, 50000), lo = pulseIn(n, LOW, 50000);
      Serial.printf("measure pin %d: high %lu us, low %lu us (expect high = %d us, period ~20000)\n", n, hi, lo,
                    stopUs);
      break;
    }
  }
}
