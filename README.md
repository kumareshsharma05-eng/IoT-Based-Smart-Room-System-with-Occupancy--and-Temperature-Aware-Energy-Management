# IoT Smart Room Energy Management System

An ESP32-based smart room that stays in **deep sleep until a PIR sensor sees motion**, then controls a
fan and bulbs from **how many people are in the room** (camera, pretrained model), the **room temperature**
(DHT11) and **manual commands** from a web dashboard. It estimates the energy used and logs data locally.

> **Status:** work in progress. The individual parts (PIR + motor, DHT11 + relay, ESP32-CAM stream and the
> person counter) were tested on hardware. The combined main firmware has not been verified end to end yet


## Features

- **Power awareness:** deep sleep with PIR wake-up; the ESP32-CAM is power-gated by a relay and is on only while counting people.
- **Intelligent energy management:** fan level = the higher of the people level and the temperature level; bulbs follow the people count; everything off when the room is empty.
- **Edge intelligence:** the ESP32-CAM streams video to a PC on the local network, where a pretrained YOLOv8n model counts people (no training needed). Only the count goes back to the ESP32.
- **Three control modes:** by people count, by temperature, or manual from the dashboard (manual returns to auto after 30 minutes).
- **Dashboard:** live temperature, people, fan, bulbs, estimated power and energy saving, Auto/Manual controls, CSV log download. Protected by a login.
- **Time synchronization:** NTP (IST, UTC+5:30).
- **Local data storage:** CSV log in flash (LittleFS) with size cap and rotation.
- **Reliability:** all outputs OFF at boot, Wi-Fi reconnect, camera/PC offline fallback (assumes 1 person while the PIR sees motion), DHT11 range checks and averaging.

## Architecture

![Block diagram](docs/images/smart_room_block_diagram.png)

```mermaid
flowchart LR
  PIR["PIR sensor"] --> ESP["ESP32 main controller"]
  DHT["DHT11"] --> ESP
  ESP -->|"relay B power switch"| CAM["ESP32-CAM"]
  CAM -->|"video over Wi-Fi"| PC["PC: person_counter.py (YOLOv8n)"]
  PC -->|"people count over Wi-Fi"| ESP
  ESP --> RELAYA["Relay A: bulbs"]
  ESP --> FAN["Motor driver + DC fan"]
  ESP --> DASH["Web dashboard"]
```

There is **no data wire** between the ESP32 and the ESP32-CAM. The only wired link is the camera's
5 V power, switched by the 1-channel relay (GPIO 33). Video and the people count travel over Wi-Fi.


**Camera round (every 60 s while occupied):** camera relay ON, wait up to 40 s for the stream and PC counter, take 5 readings and use the median, camera relay OFF. If the camera or PC is offline the system assumes 1 person.

| Occupancy | Fan (people level) | Bulbs on |
|---|---|---|
| 0 | off | 0 |
| 1-2 | low | 1 (1 person) / 2 (2-3 people) |
| 3-5 | medium | 2 |
| 6 or more | high | 2 (more with more relay channels) |

| Temperature | Fan (temperature level) |
|---|---|
| below 26 °C | off |
| 26-29 °C | low |
| 29-32 °C | medium |
| 32 °C and above | high |

Final fan level = the higher of the two, and always off when the room is empty. Thresholds and timings are constants at the top of `smart_room_system.ino`.

## Hardware

| Part | Purpose |
|---|---|
| ESP32 DevKit (30-pin) | Main controller |
| ESP32-CAM (AI-Thinker) | Video for people counting |
| PIR sensor (HC-SR501) | Motion detection and wake-up |
| DHT11 | Temperature and humidity |
| 2-channel relay module | Bulbs |
| 1-channel relay module | Switches the ESP32-CAM 5 V |
| L298N-type motor driver + DC motor | Fan |
| LED bulbs and bulb holders | Lighting |
| 5 V supply, 2 A or more | Power |
| Dot board, headers, wire | Assembly (see `docs/images/smart_room_dot_board_layout.png`) |

Pin assignments are in [docs/PIN_MAP.md](docs/PIN_MAP.md).

## Repository layout

```
firmware/
  smart_room_system/        main ESP32 firmware (PIR, DHT11, motor, relays, dashboard)
  esp32cam_stream/          ESP32-CAM MJPEG stream (falls back to RGB565 if no JPEG sensor)
pc_counter/
  person_counter.py         YOLOv8n person counter + live view, serves /count
docs/
  PIN_MAP.md
  images/                   block diagram
```

## Quick start

### 1. Main ESP32 firmware
1. Install the Arduino IDE and the **ESP32** board package. In Library Manager install **DHT sensor library** by Adafruit (accept Adafruit Unified Sensor).
2. In `firmware/smart_room_system/`, copy `secrets.example.h` to `secrets.h` and fill in your Wi-Fi name and password (2.4 GHz only), the dashboard login, and the PC's IP in `COUNTER_URL`.
3. Select board **ESP32 Dev Module**, upload, and open Serial Monitor at 115200 baud.

### 2. ESP32-CAM
1. In `firmware/esp32cam_stream/`, copy `secrets.example.h` to `secrets.h` and fill in the Wi-Fi details.
2. Select board **AI Thinker ESP32-CAM**, connect GPIO 0 to GND, upload with an FTDI adapter, then remove the GPIO 0 link and reset.
3. Serial Monitor prints `Stream ready: http://<ip>/stream`.

### 3. PC person counter
```bash
pip install -r pc_counter/requirements.txt
python pc_counter/person_counter.py --stream http://<camera-ip>/stream
```
Open `http://localhost:5000/` for the annotated live view; `http://<pc-ip>:5000/count` returns the count as JSON.
The first run downloads `yolov8n.pt` automatically. Allow port 5000 through your firewall.

### 4. Dashboard
When the ESP32 connects to Wi-Fi, Serial Monitor prints `Dashboard: http://<ip>/`. Open it on any device on the
same network (or `http://smartroom.local/`) and log in. The ESP32 is unreachable while it sleeps; trigger the PIR to wake it.


## License

MIT. See [LICENSE](LICENSE) and replace `<YOUR NAME>` with your name.
