// Smart room - all-in-one test: DHT11 + PIR + DC motor fan + relay bulb on ESP32
//
// Auto mode:
//   PIR motion  -> bulb ON, fan speed follows temperature
//   No motion for NO_MOTION_TIMEOUT_MS -> bulb OFF, fan OFF
// Manual mode (type in Serial Monitor, 115200 baud, line ending "Newline"):
//   fan 0-255   set fan speed (enters manual mode)
//   bulb 1|0    bulb on/off (enters manual mode)
//   auto        go back to auto mode
//   status      print current state
//
// Library needed (Library Manager): "DHT sensor library" by Adafruit
// (also install "Adafruit Unified Sensor" when asked)

#include <DHT.h>

// ---------- Pins ----------
const int PIR_PIN   = 27;   // PIR OUT
const int IN1_PIN   = 26;   // motor driver IN1
const int IN2_PIN   = 25;   // motor driver IN2
const int EN_PIN    = 14;   // motor driver ENA (PWM)
const int DHT_PIN   = 4;    // DHT11 DATA
const int RELAY_PIN = 32;   // relay module IN

// ---------- Settings ----------
#define DHTTYPE DHT11
const bool RELAY_ACTIVE_LOW = true;               // most relay modules: LOW = ON
const unsigned long PIR_WARMUP_MS        = 30000; // PIR warm-up after power-up
const unsigned long NO_MOTION_TIMEOUT_MS = 20000; // test value; use minutes later
const unsigned long DHT_INTERVAL_MS      = 2000;  // DHT11 max rate is about 1 read / 1 s
const unsigned long PRINT_INTERVAL_MS    = 2000;

// Temperature bands for fan speed (deg C) and PWM duty (0-255)
const float T_LOW  = 26.0;
const float T_MID  = 29.0;
const float T_HIGH = 32.0;
const int DUTY_LOW = 120, DUTY_MID = 180, DUTY_HIGH = 255;

// ---------- PWM ----------
const int PWM_FREQ = 1000;
const int PWM_RES  = 8;

DHT dht(DHT_PIN, DHTTYPE);

// ---------- State ----------
bool manualMode = false;
bool bulbOn = false;
int fanDuty = 0;
float tempC = NAN;
float humidity = NAN;
unsigned long lastMotion = 0;
unsigned long lastDhtRead = 0;
unsigned long lastPrint = 0;
bool roomActive = false;

// ---------- Outputs ----------
void pwmSetup() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(EN_PIN, PWM_FREQ, PWM_RES);
#else
  ledcSetup(0, PWM_FREQ, PWM_RES);
  ledcAttachPin(EN_PIN, 0);
#endif
}

void writePwm(int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(EN_PIN, duty);
#else
  ledcWrite(0, duty);
#endif
}

void setFan(int duty) {
  duty = constrain(duty, 0, 255);
  fanDuty = duty;
  if (duty == 0) {
    writePwm(0);
    digitalWrite(IN1_PIN, LOW);
    digitalWrite(IN2_PIN, LOW);
  } else {
    digitalWrite(IN1_PIN, HIGH);
    digitalWrite(IN2_PIN, LOW);
    writePwm(duty);
  }
}

void setBulb(bool on) {
  bulbOn = on;
  bool level = RELAY_ACTIVE_LOW ? !on : on;
  digitalWrite(RELAY_PIN, level ? HIGH : LOW);
}

// ---------- Logic ----------
int fanDutyForTemp(float t) {
  if (isnan(t)) return DUTY_LOW;   // sensor failed: safe middle-low default
  if (t >= T_HIGH) return DUTY_HIGH;
  if (t >= T_MID)  return DUTY_MID;
  if (t >= T_LOW)  return DUTY_LOW;
  return 0;
}

void readDht() {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  if (isnan(h) || isnan(t)) {
    Serial.println("DHT11 read failed (check wiring / pull-up)");
    return;
  }
  humidity = h;
  tempC = t;
}

void printStatus() {
  Serial.printf("[%s] room:%s  temp:%.1f C  hum:%.0f %%  PIR:%d  fan:%d  bulb:%s\n",
                manualMode ? "MANUAL" : "AUTO",
                roomActive ? "occupied" : "empty",
                tempC, humidity, digitalRead(PIR_PIN), fanDuty,
                bulbOn ? "ON" : "OFF");
}

void handleSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  line.toLowerCase();
  if (line.length() == 0) return;

  if (line == "auto") {
    manualMode = false;
    Serial.println("Auto mode");
  } else if (line.startsWith("fan ")) {
    manualMode = true;
    setFan(line.substring(4).toInt());
    Serial.printf("Manual: fan = %d\n", fanDuty);
  } else if (line.startsWith("bulb ")) {
    manualMode = true;
    setBulb(line.substring(5).toInt() != 0);
    Serial.printf("Manual: bulb = %s\n", bulbOn ? "ON" : "OFF");
  } else if (line == "status") {
    printStatus();
  } else {
    Serial.println("Commands: fan 0-255 | bulb 1|0 | auto | status");
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);

  // Outputs first, in the OFF state, so nothing switches on at boot
  pinMode(RELAY_PIN, OUTPUT);
  setBulb(false);
  pinMode(IN1_PIN, OUTPUT);
  pinMode(IN2_PIN, OUTPUT);
  pwmSetup();
  setFan(0);

  pinMode(PIR_PIN, INPUT);
  dht.begin();

  Serial.println("Smart room all-in-one test");
  Serial.println("Commands: fan 0-255 | bulb 1|0 | auto | status");
  Serial.printf("PIR warming up for %lu s, keep still...\n", PIR_WARMUP_MS / 1000);
  delay(2000);   // DHT11 needs a moment after power-up
  readDht();
}

void loop() {
  unsigned long now = millis();

  handleSerial();

  // Ignore the PIR while it warms up
  bool pirReady = now >= PIR_WARMUP_MS;
  bool motion = pirReady && digitalRead(PIR_PIN);

  if (motion) {
    lastMotion = now;
    if (!roomActive) {
      roomActive = true;
      Serial.println("Motion: room occupied");
    }
  }

  if (roomActive && (now - lastMotion > NO_MOTION_TIMEOUT_MS)) {
    roomActive = false;
    Serial.println("No motion timeout: room empty");
  }

  if (now - lastDhtRead >= DHT_INTERVAL_MS) {
    lastDhtRead = now;
    readDht();
  }

  if (!manualMode) {
    setBulb(roomActive);
    setFan(roomActive ? fanDutyForTemp(tempC) : 0);
  }

  if (now - lastPrint >= PRINT_INTERVAL_MS) {
    lastPrint = now;
    if (!pirReady) {
      Serial.printf("PIR warm-up: %lu s left\n", (PIR_WARMUP_MS - now) / 1000);
    } else {
      printStatus();
    }
  }

  delay(20);
}
