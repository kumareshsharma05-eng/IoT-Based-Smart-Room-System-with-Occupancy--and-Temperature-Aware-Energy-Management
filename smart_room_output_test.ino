// Smart room - output test (no PIR logic, no Wi-Fi, no camera counting)
// Checks each relay and the fan ONE AT A TIME so you can see which output
// misbehaves and whether your relay modules are active-LOW or active-HIGH.
//
// Serial Monitor: 115200 baud, line ending "Newline". Type a character + Enter:
//   1 = toggle 2-ch relay, channel 1 (GPIO32, bulb 1)
//   2 = toggle 2-ch relay, channel 2 (GPIO13, bulb 2)
//   3 = toggle 1-ch relay (GPIO33, camera power)
//   f = toggle fan
//   0 = everything OFF
//   p = flip relay polarity (active-LOW <-> active-HIGH), everything OFF
//   o = toggle open-drain mode: OFF = pin released (high-Z), ON = pin driven LOW
//       (fixes modules that stay ON when a 3.3 V HIGH is applied to a 5 V module)

#include "driver/gpio.h"

const int PIR_PIN   = 27;
const int IN1_PIN   = 26;
const int IN2_PIN   = 25;
const int EN_PIN    = 14;
const int RELAY_A1  = 32;
const int RELAY_A2  = 13;
const int RELAY_CAM = 33;

bool activeLow = true;           // most relay modules: LOW = relay ON
bool openDrain = false;          // true: OFF = release pin (INPUT), ON = drive LOW
bool a1 = false, a2 = false, cam = false, fanOn = false;

void pwmSetup() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(EN_PIN, 1000, 8);
#else
  ledcSetup(0, 1000, 8);
  ledcAttachPin(EN_PIN, 0);
#endif
}

void pwmWrite(int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(EN_PIN, duty);
#else
  ledcWrite(0, duty);
#endif
}

void relay(int pin, bool on) {
  if (openDrain) {                        // active-LOW modules only
    if (on) { pinMode(pin, OUTPUT); digitalWrite(pin, LOW); }
    else    { pinMode(pin, INPUT); }      // released: module pulls its own input up
    return;
  }
  pinMode(pin, OUTPUT);
  bool level = activeLow ? !on : on;     // level that makes the relay ON/OFF
  digitalWrite(pin, level ? HIGH : LOW);
}

void applyAll() {
  relay(RELAY_A1, a1);
  relay(RELAY_A2, a2);
  relay(RELAY_CAM, cam);
  if (fanOn) {
    digitalWrite(IN1_PIN, HIGH);
    digitalWrite(IN2_PIN, LOW);
    pwmWrite(160);
  } else {
    pwmWrite(0);
    digitalWrite(IN1_PIN, LOW);
    digitalWrite(IN2_PIN, LOW);
  }
}

void allOff() {
  a1 = a2 = cam = fanOn = false;
  applyAll();
}

void printStatus() {
  Serial.printf("mode=%s | relayA1=%s relayA2=%s camRelay=%s fan=%s | PIR=%d\n",
                openDrain ? "open-drain" : (activeLow ? "drive active-LOW" : "drive active-HIGH"),
                a1 ? "ON" : "off", a2 ? "ON" : "off", cam ? "ON" : "off",
                fanOn ? "ON" : "off", digitalRead(PIR_PIN));
}

void setup() {
  Serial.begin(115200);
  delay(300);

  // release any deep-sleep hold left by the main firmware
  const int pins[] = {RELAY_A1, RELAY_A2, RELAY_CAM, IN1_PIN, IN2_PIN, EN_PIN};
  for (int i = 0; i < 6; i++) gpio_hold_dis((gpio_num_t)pins[i]);
  gpio_deep_sleep_hold_dis();

  pinMode(PIR_PIN, INPUT);
  pinMode(RELAY_A1, OUTPUT);
  pinMode(RELAY_A2, OUTPUT);
  pinMode(RELAY_CAM, OUTPUT);
  pinMode(IN1_PIN, OUTPUT);
  pinMode(IN2_PIN, OUTPUT);
  pwmSetup();
  allOff();

  Serial.println();
  Serial.println("Output test ready. Everything should be OFF now.");
  Serial.println("1 = relay A ch1 | 2 = relay A ch2 | 3 = camera relay | f = fan | 0 = all off | p = flip polarity | o = open-drain mode");
  printStatus();
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '1') a1 = !a1;
    else if (c == '2') a2 = !a2;
    else if (c == '3') cam = !cam;
    else if (c == 'f') fanOn = !fanOn;
    else if (c == '0') { allOff(); }
    else if (c == 'p') { allOff(); openDrain = false; activeLow = !activeLow; Serial.println("Polarity flipped, everything OFF"); }
    else if (c == 'o') { allOff(); openDrain = !openDrain; if (openDrain) activeLow = true; allOff(); Serial.println(openDrain ? "Open-drain mode ON" : "Open-drain mode OFF"); }
    else continue;
    applyAll();
    printStatus();
  }

  static unsigned long last = 0;
  if (millis() - last > 2000) {
    last = millis();
    printStatus();
  }
}
