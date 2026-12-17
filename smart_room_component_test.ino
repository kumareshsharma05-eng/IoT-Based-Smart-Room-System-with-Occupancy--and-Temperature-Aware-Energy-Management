// Smart room - component test: PIR + motor driver + DC motor on ESP32
// Change TEST_MODE, upload, open Serial Monitor at 115200 baud.
//
// TEST_MODE 1: print PIR state only (motor off)
// TEST_MODE 2: motor test (forward, ramp speed, stop, reverse)
// TEST_MODE 3: PIR controls motor (motion -> fan on, no motion for timeout -> off)
// TEST_MODE 4: deep sleep, PIR wakes ESP32, motor runs briefly, back to sleep

#define TEST_MODE 1

// ---------- Pins (L298N / L293D style driver) ----------
const int PIR_PIN = 27;   // PIR OUT (GPIO27 supports deep-sleep wake-up)
const int IN1_PIN = 26;   // direction pin 1
const int IN2_PIN = 25;   // direction pin 2
const int EN_PIN  = 14;   // enable / PWM speed pin (ENA)

// ---------- PWM settings ----------
const int PWM_FREQ = 1000;   // 1 kHz
const int PWM_RES  = 8;      // 8-bit: 0-255

// ---------- Timing ----------
const unsigned long PIR_WARMUP_MS = 30000;   // PIR needs ~30-60 s after power-up
const unsigned long NO_MOTION_TIMEOUT_MS = 20000;  // test value; use minutes in the real system

void pwmSetup() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(EN_PIN, PWM_FREQ, PWM_RES);
#else
  ledcSetup(0, PWM_FREQ, PWM_RES);
  ledcAttachPin(EN_PIN, 0);
#endif
}

void setSpeed(int duty) {
  duty = constrain(duty, 0, 255);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(EN_PIN, duty);
#else
  ledcWrite(0, duty);
#endif
}

void motorForward(int duty) {
  digitalWrite(IN1_PIN, HIGH);
  digitalWrite(IN2_PIN, LOW);
  setSpeed(duty);
}

void motorReverse(int duty) {
  digitalWrite(IN1_PIN, LOW);
  digitalWrite(IN2_PIN, HIGH);
  setSpeed(duty);
}

void motorStop() {
  setSpeed(0);
  digitalWrite(IN1_PIN, LOW);
  digitalWrite(IN2_PIN, LOW);
}

void pirWarmup() {
  Serial.println("PIR warming up, keep still...");
  for (unsigned long t = 0; t < PIR_WARMUP_MS; t += 1000) {
    delay(1000);
  }
  Serial.println("PIR ready");
}

// ---------- Mode 1 ----------
void testPir() {
  static int last = -1;
  int s = digitalRead(PIR_PIN);
  if (s != last) {
    Serial.println(s ? "MOTION detected" : "No motion");
    last = s;
  }
  delay(50);
}

// ---------- Mode 2 ----------
void testMotor() {
  Serial.println("Forward, ramping up");
  for (int d = 0; d <= 255; d += 15) {
    motorForward(d);
    Serial.printf("duty = %d\n", d);
    delay(400);
  }
  Serial.println("Stop");
  motorStop();
  delay(1500);

  Serial.println("Reverse, half speed");
  motorReverse(128);
  delay(2000);

  Serial.println("Stop");
  motorStop();
  delay(3000);
}

// ---------- Mode 3 ----------
void pirControlsMotor() {
  static bool running = false;
  static unsigned long lastMotion = 0;

  if (digitalRead(PIR_PIN)) {
    lastMotion = millis();
    if (!running) {
      Serial.println("Motion -> motor ON");
      motorForward(180);
      running = true;
    }
  }

  if (running && millis() - lastMotion > NO_MOTION_TIMEOUT_MS) {
    Serial.println("No motion timeout -> motor OFF");
    motorStop();
    running = false;
  }
  delay(50);
}

// ---------- Mode 4 ----------
void deepSleepTest() {
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  if (cause == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println("Woke up by PIR");
  } else {
    Serial.println("First boot (not a PIR wake-up)");
  }

  Serial.println("Running motor for 5 s");
  motorForward(180);
  delay(5000);
  motorStop();

  // PIR output must be LOW before sleeping, otherwise it wakes immediately.
  Serial.println("Waiting for PIR to go LOW...");
  while (digitalRead(PIR_PIN)) delay(100);

  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIR_PIN, 1);  // wake on HIGH
  Serial.println("Going to deep sleep");
  Serial.flush();
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(PIR_PIN, INPUT);
  pinMode(IN1_PIN, OUTPUT);
  pinMode(IN2_PIN, OUTPUT);
  pwmSetup();
  motorStop();

  Serial.printf("Test mode %d\n", TEST_MODE);

#if TEST_MODE == 1 || TEST_MODE == 3
  pirWarmup();
#endif
#if TEST_MODE == 4
  esp_sleep_wakeup_cause_t c = esp_sleep_get_wakeup_cause();
  if (c != ESP_SLEEP_WAKEUP_EXT0) pirWarmup();   // warm up only on a cold boot
  deepSleepTest();
#endif
}

void loop() {
#if TEST_MODE == 1
  testPir();
#elif TEST_MODE == 2
  testMotor();
#elif TEST_MODE == 3
  pirControlsMotor();
#endif
}
