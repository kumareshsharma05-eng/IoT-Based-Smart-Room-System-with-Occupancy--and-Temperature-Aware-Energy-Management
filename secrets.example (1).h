// Copy this file to secrets.h (same folder) and edit the values.
// secrets.h is listed in .gitignore, so your passwords are never committed.
#pragma once

const char* WIFI_SSID = "YOUR_WIFI_NAME";        // 2.4 GHz network only
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

// Dashboard login (http://<esp32-ip>/)
const char* WEB_USER = "admin";
const char* WEB_PASS = "change-me";

// PC running pc_counter/person_counter.py (reserve this IP in your router)
const char* COUNTER_URL = "http://192.168.1.100:5000/count";
