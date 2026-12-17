# Pin map and pin modes

Pin numbers are ESP32 GPIO numbers for the common 30-pin DevKit V1. Check the labels printed on your board.

| Component | Component pin | ESP32 pin | Mode in firmware | Active level and notes |
|---|---|---|---|---|
| PIR (HC-SR501) | OUT | GPIO 27 | `INPUT` | HIGH = motion. Also the deep-sleep wake-up pin (wakes on HIGH). |
| | VCC / GND | VIN (5 V) / GND | n/a | Outputs 3.3 V logic. |
| Relay A, 2-channel (bulbs) | IN1 | GPIO 32 | output (open-drain by default) | Active-LOW. Bulb 1. |
| | IN2 | GPIO 13 | output (open-drain by default) | Active-LOW. Bulb 2. |
| | VCC / GND | 5 V / GND | n/a | |
| Relay B, 1-channel (camera power) | IN | GPIO 33 | output (open-drain by default) | Active-LOW. |
| | VCC / GND | 5 V / GND | n/a | COM to 5 V, NO to ESP32-CAM 5V pin, leave NC empty. |
| Motor driver (L298N type) | IN1 | GPIO 26 | `OUTPUT` | HIGH with IN2 LOW = forward. |
| | IN2 | GPIO 25 | `OUTPUT` | Kept LOW. |
| | ENA | GPIO 14 | PWM (LEDC, 1 kHz, 8-bit) | Duty 0-255 = fan speed. Remove the ENA jumper. |
| | GND | GND | n/a | Common ground with the motor supply. |
| DHT11 | DATA | GPIO 4 | handled by the DHT library | 10 kOhm pull-up to 3V3 if it is a bare sensor. |
| | VCC / GND | 3V3 / GND | n/a | |
| ESP32-CAM | 5V / GND | via relay B / supply GND | no GPIO connection | Video over Wi-Fi. GPIO 0 to GND only while flashing. |

Notes:
- Outputs are driven to OFF first at boot, and held OFF during deep sleep (`gpio_hold`).
- Strapping pins (GPIO 0, 2, 12, 15) and input-only pins (GPIO 34-39) are not used for outputs.
- GPIO 14 can emit a very short PWM burst at boot; harmless because IN1 and IN2 are low.
