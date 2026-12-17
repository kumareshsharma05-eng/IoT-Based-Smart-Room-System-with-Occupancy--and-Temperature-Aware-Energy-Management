// =====================================================================
// IoT Smart Room Energy Management System - main controller (ESP32)
//
// Flow (from the project plan):
//   1. Everything sleeps (deep sleep, camera unpowered) until the PIR sees motion.
//   2. PIR wakes the ESP32 -> bulb turns on at once -> Wi-Fi, NTP, web dashboard start.
//   3. ESP32 powers the ESP32-CAM through a MOSFET. The camera streams to the PC,
//      the PC (person_counter.py) counts people and serves http://PC:5000/count.
//      The ESP32 reads the count a few times, then powers the camera off again
//      and repeats every CAM_PERIOD_MS while the room is occupied.
//   4. AUTO mode: fan and bulbs follow people count and temperature.
//      MANUAL mode: dashboard (phone/PC browser) sets fan and bulbs directly.
//   5. No motion for NO_MOTION_TIMEOUT_MS -> all off -> deep sleep again.
//
// Library to install (Library Manager): "DHT sensor library" by Adafruit
// (+ "Adafruit Unified Sensor"). Everything else is built into the ESP32 core.
// Board: "ESP32 Dev Module". Open Serial Monitor at 115200 baud.
// =====================================================================

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <DHT.h>
#include <time.h>
#include "driver/gpio.h"
#include "esp_sleep.h"

// ---------------------------------------------------------------------
// USER SETTINGS - change these
// ---------------------------------------------------------------------
// Wi-Fi name/password, dashboard login and the PC counter address live in secrets.h,
// which is NOT committed to Git. Copy secrets.example.h to secrets.h and edit it.
#include "secrets.h"

// ---------------------------------------------------------------------
// PINS
// ---------------------------------------------------------------------
const int PIR_PIN     = 27;   // PIR OUT (also the deep-sleep wake-up pin)
const int IN1_PIN     = 26;   // motor driver IN1
const int IN2_PIN     = 25;   // motor driver IN2
const int EN_PIN      = 14;   // motor driver ENA (PWM speed)
const int DHT_PIN     = 4;    // DHT11 DATA
const int CAM_PWR_PIN = 33;   // 1-channel relay IN that powers the ESP32-CAM (GPIO 34-39 are input-only, never use them for relays)

// 2-channel relay module for the bulbs: IN1 -> GPIO 32 (bulb 1), IN2 -> GPIO 13 (bulb 2).
// 1 person = bulb 1, 2-3 people = bulbs 1+2. Add more pins here if you add channels.
const int BULB_PINS[] = {32, 13};
const int NUM_BULBS = sizeof(BULB_PINS) / sizeof(BULB_PINS[0]);
const bool RELAY_ACTIVE_LOW = true;   // most relay modules: LOW = ON (set false if yours turns ON with HIGH)

// Relays stay ON even when the pin is HIGH? That happens with 5 V opto relay modules driven
// by 3.3 V GPIOs. Set this to true: the pin then floats (open-drain) instead of driving 3.3 V,
// which switches those modules fully OFF. Only for active-LOW modules.
const bool RELAY_OPEN_DRAIN = true;

// Camera power switch on CAM_PWR_PIN (GPIO 33 -> relay module IN -> ESP32-CAM 5 V):
//   Relay module that turns on with LOW (most modules) -> CAM_PWR_ACTIVE_HIGH = false  <- your setup
//   Relay module that turns on with HIGH, MOSFET, or NPN -> CAM_PWR_ACTIVE_HIGH = true
//   No switch (camera wired straight to 5 V for testing)  -> CAM_SWITCH_ENABLED = false
// If the camera is ON when it should be OFF (and the reverse), flip CAM_PWR_ACTIVE_HIGH.
const bool CAM_SWITCH_ENABLED  = true;
const bool CAM_PWR_ACTIVE_HIGH = false;

// ---------------------------------------------------------------------
// TUNING
// ---------------------------------------------------------------------
const unsigned long NO_MOTION_TIMEOUT_MS = 60000UL;        // 1 min for testing; use 300000 (5 min) in the room
const unsigned long MANUAL_TIMEOUT_MS    = 30UL * 60000UL; // manual mode returns to auto after 30 min

const unsigned long CAM_PERIOD_MS       = 60000UL;  // re-count people every 60 s while occupied
const unsigned long CAM_BOOT_TIMEOUT_MS = 40000UL;  // give up if camera/PC chain is not online by then
const unsigned long CAM_SETTLE_MS       = 4000UL;   // let the PC's smoothing flush old counts
const int CAM_SAMPLES = 5;                          // readings per counting round (median is used)
// false = camera relay switches OFF after every counting round (saves power).
// true  = camera stays ON while the room is occupied, so you can watch the live view
//         at http://<PC-IP>:5000/ (use this for testing and demos).
const bool CAM_KEEP_ON = false;

const unsigned long PIR_WARMUP_MS   = 30000UL;   // after a cold power-up the PIR is ignored this long (outputs stay OFF)
const unsigned long DHT_INTERVAL_MS = 2000UL;
const unsigned long LOG_INTERVAL_MS = 60000UL;

// Temperature bands (deg C) and fan PWM duty (0-255)
const float T_LOW = 26.0f, T_MID = 29.0f, T_HIGH = 32.0f;
const int DUTY_LOW = 120, DUTY_MID = 180, DUTY_HIGH = 255;
const int DUTY_MIN_RUN = 90;   // lowest duty at which your motor still turns

// Estimated power draw (watts) for the energy estimate - set to your real parts
const float ESP_W   = 0.6f;    // ESP32 + sensors awake
const float CAM_W   = 1.5f;    // ESP32-CAM streaming + relay coil
const float BULB_W  = 9.0f;    // one LED bulb
const float FAN_W   = 3.0f;    // fan at full speed
const float SLEEP_W = 0.15f;   // whole system in deep sleep
const float P_FULL  = ESP_W + CAM_W + NUM_BULBS * BULB_W + FAN_W;  // "always on, everything full" baseline

// ---------------------------------------------------------------------
// OBJECTS AND STATE
// ---------------------------------------------------------------------
DHT dht(DHT_PIN, DHT11);
WebServer server(80);

const int PWM_FREQ = 1000;
const int PWM_RES  = 8;

// Survive deep sleep
RTC_DATA_ATTR float  energyWh   = 0;   // estimated energy used
RTC_DATA_ATTR time_t t0         = 0;   // when we started counting (for the baseline)
RTC_DATA_ATTR time_t sleepStart = 0;   // when the last deep sleep began

bool manualMode = false;
int  manualFanPct = 0;
int  manualBulbs = 0;
unsigned long manualSince = 0;

unsigned long lastMotion = 0;
unsigned long pirIgnoreUntil = 0;   // PIR readings ignored until this time (cold-boot warm-up)
int  peopleNow = 0;
int  fanDuty = 0;
int  bulbsOn = 0;

// DHT11
float tempC = NAN, humidity = NAN;
bool  dhtOk = false;
int   dhtFails = 0;
unsigned long lastDhtOk = 0;
float tempBuf[5];
int   tempN = 0, tempIdx = 0;

// Camera counting
enum CamState { CAM_IDLE, CAM_BOOTING, CAM_SETTLING, CAM_SAMPLING };
CamState camState = CAM_IDLE;
bool camPoweredOn = false;
bool camEverRun = false;
bool camValid = false;
int  camCount = 0;
unsigned long camCountTime = 0;
unsigned long camT0 = 0, camLastCycle = 0, lastSample = 0;
int camSamples[CAM_SAMPLES];
int nSamples = 0, sampleFails = 0;

// Network
bool netInit = false;
unsigned long lastWifiTry = 0;

// Timing helpers
unsigned long lastDht = 0, lastLog = 0, lastPrint = 0, lastEnergyMs = 0;
bool fsOk = false;

// ---------------------------------------------------------------------
// OUTPUT HELPERS
// ---------------------------------------------------------------------
void holdPin(int pin, bool en) {
  if (en) gpio_hold_en((gpio_num_t)pin);
  else    gpio_hold_dis((gpio_num_t)pin);
}

// Keep outputs at their OFF level during deep sleep (relay, motor, camera switch)
void holdAll(bool en) {
  for (int i = 0; i < NUM_BULBS; i++) holdPin(BULB_PINS[i], en);
  holdPin(IN1_PIN, en);
  holdPin(IN2_PIN, en);
  holdPin(EN_PIN, en);
  holdPin(CAM_PWR_PIN, en);
  if (en) gpio_deep_sleep_hold_en();
  else    gpio_deep_sleep_hold_dis();
}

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

void setBulbs(int n) {
  n = constrain(n, 0, NUM_BULBS);
  bulbsOn = n;
  for (int i = 0; i < NUM_BULBS; i++) {
    bool on = (i < n);
    bool level = RELAY_ACTIVE_LOW ? !on : on;
    digitalWrite(BULB_PINS[i], level ? HIGH : LOW);
  }
}

void camPower(bool on) {
  camPoweredOn = on;
  if (!CAM_SWITCH_ENABLED) return;   // camera is wired straight to 5 V
  digitalWrite(CAM_PWR_PIN, (on == CAM_PWR_ACTIVE_HIGH) ? HIGH : LOW);
}

// All outputs to a safe OFF state, then release any deep-sleep hold
void initOutputs() {
  uint8_t relayMode = RELAY_OPEN_DRAIN ? OUTPUT_OPEN_DRAIN : OUTPUT;
  for (int i = 0; i < NUM_BULBS; i++) pinMode(BULB_PINS[i], relayMode);
  pinMode(IN1_PIN, OUTPUT);
  pinMode(IN2_PIN, OUTPUT);
  pinMode(CAM_PWR_PIN, relayMode);
  pwmSetup();
  setBulbs(0);
  setFan(0);
  camPower(false);
  holdAll(false);
}

int pctToDuty(int pct) {
  if (pct <= 0) return 0;
  return map(constrain(pct, 1, 100), 1, 100, DUTY_MIN_RUN, 255);
}

// ---------------------------------------------------------------------
// SENSORS (data quality: range check, fault counter, moving average)
// ---------------------------------------------------------------------
void readDht() {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  if (isnan(h) || isnan(t) || t < 0 || t > 50 || h < 20 || h > 90) {   // DHT11 valid ranges
    if (++dhtFails >= 5) dhtOk = false;
    return;
  }
  dhtFails = 0;
  dhtOk = true;
  lastDhtOk = millis();
  tempBuf[tempIdx] = t;
  tempIdx = (tempIdx + 1) % 5;
  if (tempN < 5) tempN++;
  float sum = 0;
  for (int i = 0; i < tempN; i++) sum += tempBuf[i];
  tempC = sum / tempN;
  humidity = h;
}

// ---------------------------------------------------------------------
// CONTROL LOGIC
// ---------------------------------------------------------------------
bool motionRecent() {
  return (millis() - lastMotion) < NO_MOTION_TIMEOUT_MS;
}

// People in the room. No motion for the timeout -> 0.
// Camera says 0 but the PIR moved recently -> at least 1 (someone may be sitting still).
// No valid camera count (camera/PC offline) -> assume 1 while motion is recent.
int effectivePeople() {
  if (!motionRecent()) return 0;
  int n = camValid ? camCount : 1;
  return max(n, 1);
}

int dutyForPeople(int n) {
  if (n <= 0) return 0;
  if (n <= 2) return DUTY_LOW;
  if (n <= 5) return DUTY_MID;
  return DUTY_HIGH;
}

int dutyForTemp() {
  if (!dhtOk) return DUTY_LOW;   // sensor fault: safe default
  if (tempC >= T_HIGH) return DUTY_HIGH;
  if (tempC >= T_MID)  return DUTY_MID;
  if (tempC >= T_LOW)  return DUTY_LOW;
  return 0;
}

int bulbsForPeople(int n) {
  int b = (n <= 0) ? 0 : (n == 1) ? 1 : (n <= 3) ? 2 : 3;
  return min(b, NUM_BULBS);
}

void updateOutputs() {
  int n = effectivePeople();
  peopleNow = n;
  if (manualMode) {
    setFan(pctToDuty(manualFanPct));
    setBulbs(manualBulbs);
  } else {
    int duty = (n == 0) ? 0 : max(dutyForPeople(n), dutyForTemp());
    setFan(duty);
    setBulbs(bulbsForPeople(n));
  }
}

// ---------------------------------------------------------------------
// ESP32-CAM / PC PERSON COUNT
// ---------------------------------------------------------------------
bool fetchCount(int &count, bool &online) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setConnectTimeout(2000);
  http.setTimeout(2000);
  if (!http.begin(COUNTER_URL)) return false;
  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }
  String b = http.getString();
  http.end();

  int i = b.indexOf("\"count\"");
  if (i < 0) return false;
  int colon = b.indexOf(':', i);
  count = b.substring(colon + 1).toInt();

  online = false;
  int j = b.indexOf("\"online\"");
  if (j >= 0) {
    int c2 = b.indexOf(':', j);
    int end = b.indexOf(',', c2);
    if (end < 0) end = b.indexOf('}', c2);
    online = b.substring(c2 + 1, end).indexOf("true") >= 0;
  }
  return true;
}

void camFinish(bool ok) {
  if (!(CAM_KEEP_ON && ok)) camPower(false);
  camState = CAM_IDLE;
  camLastCycle = millis();
  camEverRun = true;
  if (ok) Serial.println(camPoweredOn ? "Camera round done, camera stays ON" : "Camera round done, camera OFF");
  else    Serial.println("Camera round failed (not online in time), camera OFF, using PIR fallback");
}

void camLoop() {
  unsigned long now = millis();
  bool want = !manualMode && WiFi.status() == WL_CONNECTED && motionRecent();

  if (!want) {
    if (camState != CAM_IDLE) {
      camPower(false);
      camState = CAM_IDLE;
    }
    if (!motionRecent()) {          // room empty: forget the old count
      camValid = false;
      camEverRun = false;
    }
    return;
  }

  if (camValid && now - camCountTime > 3 * CAM_PERIOD_MS) camValid = false;   // stale count

  switch (camState) {
    case CAM_IDLE:
      if (!camEverRun || now - camLastCycle >= CAM_PERIOD_MS) {
        camPower(true);
        camState = CAM_BOOTING;
        camT0 = now;
        lastSample = 0;
        Serial.println("Camera ON, waiting for stream and PC counter...");
      }
      break;

    case CAM_BOOTING: {
      if (now - camT0 > CAM_BOOT_TIMEOUT_MS) {
        camFinish(false);
        break;
      }
      if (now - lastSample < 2000) break;
      lastSample = now;
      int c;
      bool on;
      if (fetchCount(c, on) && on) {
        camState = CAM_SETTLING;
        camT0 = now;
        Serial.println("Camera online");
      }
      break;
    }

    case CAM_SETTLING:
      if (now - camT0 >= CAM_SETTLE_MS) {
        camState = CAM_SAMPLING;
        nSamples = 0;
        sampleFails = 0;
        lastSample = 0;
      }
      break;

    case CAM_SAMPLING: {
      if (now - lastSample < 1000) break;
      lastSample = now;
      int c;
      bool on;
      if (fetchCount(c, on) && on) {
        camSamples[nSamples++] = c;
      } else if (++sampleFails >= 3) {
        camFinish(false);
        break;
      }
      if (nSamples >= CAM_SAMPLES) {
        for (int a = 1; a < CAM_SAMPLES; a++) {          // insertion sort, then take the median
          int v = camSamples[a], k = a - 1;
          while (k >= 0 && camSamples[k] > v) { camSamples[k + 1] = camSamples[k]; k--; }
          camSamples[k + 1] = v;
        }
        camCount = camSamples[CAM_SAMPLES / 2];
        camValid = true;
        camCountTime = now;
        Serial.printf("People counted: %d\n", camCount);
        camFinish(true);
      }
      break;
    }
  }
}

// ---------------------------------------------------------------------
// ENERGY ESTIMATE
// ---------------------------------------------------------------------
float wattsNow() {
  float w = ESP_W;
  if (camPoweredOn) w += CAM_W;
  w += bulbsOn * BULB_W;
  w += (fanDuty / 255.0f) * FAN_W;
  return w;
}

void energyTick() {
  unsigned long now = millis();
  energyWh += wattsNow() * (now - lastEnergyMs) / 3600000.0f;
  lastEnergyMs = now;
}

float baselineWh() {
  time_t n = time(nullptr);
  if (t0 == 0 || n < 1700000000 || n <= t0) return 0;
  return P_FULL * (float)(n - t0) / 3600.0f;
}

// ---------------------------------------------------------------------
// LOCAL STORAGE (CSV log in flash, capped in size)
// ---------------------------------------------------------------------
void logRow() {
  if (!fsOk) return;
  File chk = LittleFS.open("/log.csv", FILE_READ);
  size_t sz = chk ? chk.size() : 0;
  if (chk) chk.close();
  if (sz > 100000) {                      // rotate so flash never fills up
    LittleFS.remove("/log_old.csv");
    LittleFS.rename("/log.csv", "/log_old.csv");
    sz = 0;
  }
  File f = LittleFS.open("/log.csv", FILE_APPEND);
  if (!f) return;
  if (sz == 0) f.println("epoch,temp_c,hum_pct,people,fan_duty,bulbs,mode,cam_valid,watts_est");
  f.printf("%ld,%.1f,%.0f,%d,%d,%d,%s,%d,%.1f\n",
           (long)time(nullptr), tempC, humidity, peopleNow, fanDuty, bulbsOn,
           manualMode ? "manual" : "auto", camValid ? 1 : 0, wattsNow());
  f.close();
}

// ---------------------------------------------------------------------
// WEB DASHBOARD (basic-auth protected)
// ---------------------------------------------------------------------
const char PAGE[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Smart Room</title>
<style>
body{font-family:system-ui,sans-serif;margin:0;padding:16px;background:#f4f5f7;color:#1c1c1c;max-width:560px}
.card{background:#fff;border-radius:12px;padding:16px;margin-bottom:12px;box-shadow:0 1px 3px #0002}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.grid .card{margin:0}
.big{font-size:28px;font-weight:600}.lbl{font-size:12px;color:#666}
button{padding:10px 16px;border:0;border-radius:8px;background:#2f6fcf;color:#fff;font-size:15px;margin:4px 4px 4px 0}
input[type=range]{width:100%}
</style></head><body>
<h2>Smart Room</h2>
<div class="grid">
<div class="card"><div class="lbl">Temperature</div><div class="big" id="t">-</div></div>
<div class="card"><div class="lbl">People</div><div class="big" id="p">-</div><div class="lbl" id="ps"></div></div>
<div class="card"><div class="lbl">Fan</div><div class="big" id="f">-</div></div>
<div class="card"><div class="lbl">Bulbs on</div><div class="big" id="b">-</div></div>
</div>
<div class="card" style="margin-top:12px">
<div class="lbl">Mode: <b id="m">-</b></div>
<button onclick="send('mode=auto')">Auto</button><button onclick="send('mode=manual')">Manual</button>
<p class="lbl">Fan speed <span id="fv"></span></p>
<input type="range" id="fan" min="0" max="100" step="10" oninput="q('fv').textContent=this.value+'%'" onchange="send('fan='+this.value)">
<p class="lbl">Bulbs</p><div id="bb"></div>
</div>
<div class="card"><div class="lbl">Estimated power and energy</div><div id="e">-</div>
<div class="lbl" id="s"></div><p><a href="/log">Download log (CSV)</a></p></div>
<script>
var built=false;
function q(i){return document.getElementById(i);}
function send(x){fetch('/api/set?'+x).then(load);}
async function load(){
 try{
  var d=await (await fetch('/api/state')).json();
  q('t').innerHTML=d.temp===null?'--':d.temp+' &deg;C';
  q('p').textContent=d.people;
  q('ps').textContent=d.camValid?'counted by camera':'estimated from PIR';
  q('f').textContent=d.fan+'%';
  q('b').textContent=d.bulbs+' / '+d.numBulbs;
  q('m').textContent=d.mode+(d.mode=='auto'&&d.sleepIn>=0?' (sleeps in '+d.sleepIn+' s without motion)':'');
  q('e').textContent=d.watts.toFixed(1)+' W now  |  '+d.wh.toFixed(2)+' Wh used';
  q('s').textContent=d.saving>=0?'Estimated saving vs always-on: '+d.saving+'%':'Saving appears once the clock is synced';
  if(!built){for(var i=0;i<=d.numBulbs;i++){var bt=document.createElement('button');bt.textContent=i;bt.onclick=(function(n){return function(){send('bulbs='+n);};})(i);q('bb').appendChild(bt);}built=true;}
  if(d.mode=='auto'||document.activeElement!==q('fan')){q('fan').value=d.fan;q('fv').textContent=d.fan+'%';}
 }catch(e){}
}
setInterval(load,2000);load();
</script></body></html>
)rawliteral";

bool authOk() {
  if (!server.authenticate(WEB_USER, WEB_PASS)) {
    server.requestAuthentication();
    return false;
  }
  return true;
}

String stateJson() {
  float base = baselineWh();
  int saving = (base > 0.05f) ? (int)lroundf(100.0f * (1.0f - energyWh / base)) : -1;
  long sleepIn = manualMode ? -1
                 : (long)((NO_MOTION_TIMEOUT_MS - min(NO_MOTION_TIMEOUT_MS, millis() - lastMotion)) / 1000UL);
  String s = "{";
  s += "\"mode\":\"" + String(manualMode ? "manual" : "auto") + "\"";
  s += ",\"temp\":" + (dhtOk ? String(tempC, 1) : String("null"));
  s += ",\"hum\":" + (dhtOk ? String(humidity, 0) : String("null"));
  s += ",\"people\":" + String(peopleNow);
  s += ",\"camValid\":" + String(camValid ? "true" : "false");
  s += ",\"fan\":" + String(fanDuty * 100 / 255);
  s += ",\"bulbs\":" + String(bulbsOn);
  s += ",\"numBulbs\":" + String(NUM_BULBS);
  s += ",\"watts\":" + String(wattsNow(), 1);
  s += ",\"wh\":" + String(energyWh, 2);
  s += ",\"saving\":" + String(saving);
  s += ",\"sleepIn\":" + String(sleepIn);
  s += "}";
  return s;
}

void enterManual() {
  if (!manualMode) {                       // start from the current outputs so nothing jumps
    manualFanPct = fanDuty * 100 / 255;
    manualBulbs = bulbsOn;
    manualMode = true;
  }
  manualSince = millis();
}

void handleRoot() {
  if (!authOk()) return;
  server.send_P(200, "text/html", PAGE);
}

void handleState() {
  if (!authOk()) return;
  server.send(200, "application/json", stateJson());
}

void handleSet() {
  if (!authOk()) return;
  if (server.hasArg("mode")) {
    if (server.arg("mode") == "auto") manualMode = false;
    else enterManual();
  }
  if (server.hasArg("fan")) {
    enterManual();
    manualFanPct = constrain(server.arg("fan").toInt(), 0, 100);
  }
  if (server.hasArg("bulbs")) {
    enterManual();
    manualBulbs = constrain(server.arg("bulbs").toInt(), 0, NUM_BULBS);
  }
  updateOutputs();
  server.send(200, "application/json", stateJson());
}

void handleLog() {
  if (!authOk()) return;
  File f = LittleFS.open("/log.csv", FILE_READ);
  if (!f) {
    server.send(404, "text/plain", "No log yet");
    return;
  }
  server.streamFile(f, "text/csv");
  f.close();
}

void startServer() {
  server.on("/", handleRoot);
  server.on("/api/state", handleState);
  server.on("/api/set", handleSet);
  server.on("/log", handleLog);
  server.begin();
}

// ---------------------------------------------------------------------
// NETWORK (non-blocking so the bulb and fan work even with no Wi-Fi)
// ---------------------------------------------------------------------
void netLoop() {
  bool conn = (WiFi.status() == WL_CONNECTED);
  if (conn && !netInit) {
    netInit = true;
    configTime(19800, 0, "pool.ntp.org", "time.google.com");   // IST = UTC+5:30
    MDNS.begin("smartroom");
    startServer();
    Serial.print("Wi-Fi connected. Dashboard: http://");
    Serial.print(WiFi.localIP());
    Serial.println("/  (or http://smartroom.local/)");
  }
  if (!conn && millis() - lastWifiTry > 15000UL) {   // reconnect with back-off
    lastWifiTry = millis();
    WiFi.reconnect();
  }
  if (conn && netInit) server.handleClient();
}

// ---------------------------------------------------------------------
// DEEP SLEEP
// ---------------------------------------------------------------------
void goToSleep() {
  Serial.println("Room empty: all off, going to deep sleep");
  energyTick();
  setFan(0);
  setBulbs(0);
  camPower(false);
  if (time(nullptr) > 1700000000) sleepStart = time(nullptr);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  holdAll(true);                                            // outputs stay OFF while asleep
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIR_PIN, 1);     // wake on PIR HIGH
  Serial.flush();
  esp_deep_sleep_start();
}

// ---------------------------------------------------------------------
// SETUP / LOOP
// ---------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(200);

  bool wokeByPir = (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0);

  initOutputs();                 // safe OFF state first
  pinMode(PIR_PIN, INPUT);
  dht.begin();
  fsOk = LittleFS.begin(true);

  lastEnergyMs = millis();
  if (wokeByPir) {
    lastMotion = millis();                              // real motion woke us: room is occupied
  } else {
    lastMotion = millis() - NO_MOTION_TIMEOUT_MS;       // cold power-up: room counts as EMPTY
    pirIgnoreUntil = millis() + PIR_WARMUP_MS;          // PIR gives false triggers while warming up
  }

  if (wokeByPir) {
    Serial.println("Woke up by PIR");
    setBulbs(1);                 // light on immediately, before Wi-Fi is even up
    if (sleepStart > 0 && time(nullptr) > sleepStart) {
      energyWh += SLEEP_W * (float)(time(nullptr) - sleepStart) / 3600.0f;
    }
    sleepStart = 0;
  } else {
    Serial.println("Cold boot: everything stays OFF, PIR warming up, then sleep until motion");
  }

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("smartroom");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  lastWifiTry = millis();
}

void loop() {
  unsigned long now = millis();

  netLoop();

  bool pirReady = (now >= pirIgnoreUntil);
  bool pir = pirReady && digitalRead(PIR_PIN);
  if (pir) lastMotion = now;

  if (now - lastDht >= DHT_INTERVAL_MS) {
    lastDht = now;
    readDht();
  }
  if (dhtOk && now - lastDhtOk > 30000UL) dhtOk = false;      // stale sensor

  if (manualMode && now - manualSince > MANUAL_TIMEOUT_MS) {
    manualMode = false;
    Serial.println("Manual timeout: back to auto");
  }

  if (t0 == 0 && time(nullptr) > 1700000000) t0 = time(nullptr);   // clock synced

  camLoop();
  updateOutputs();
  energyTick();

  if (now - lastLog >= LOG_INTERVAL_MS) {
    lastLog = now;
    logRow();
  }

  if (now - lastPrint >= 5000UL) {
    lastPrint = now;
    Serial.printf("[%s] pir=%d people=%d (%s) temp=%.1f hum=%.0f fan=%d bulbs=%d cam=%s wifi=%d %.1fW %.2fWh\n",
                  manualMode ? "MANUAL" : "AUTO", digitalRead(PIR_PIN), peopleNow, camValid ? "camera" : "PIR est.",
                  tempC, humidity, fanDuty, bulbsOn, camPoweredOn ? "ON" : "off",
                  WiFi.status() == WL_CONNECTED, wattsNow(), energyWh);
  }

  // Sleep only in auto mode, after the timeout, and only when the PIR output is LOW
  if (!manualMode && pirReady && !motionRecent() && !pir) goToSleep();

  delay(10);
}
