# IoT Smart Room Energy Management System

An ESP32-based smart room that stays in **deep sleep until a PIR sensor sees motion**, then controls a
fan and bulbs from **how many people are in the room** (camera, pretrained model), the **room temperature**
(DHT11) and **manual commands** from a web dashboard. It estimates the energy used and logs data locally.

> **Status:** work in progress. The individual parts (PIR + motor, DHT11 + relay, ESP32-CAM stream and the
> person counter) were tested on hardware. The combined main firmware has not been verified end to end yet
> (see [Known issues](#known-issues)).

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

## Algorithm

```mermaid
flowchart TD
  A(["Power on or PIR wake-up"]) --> B{"Woke by PIR?"}
  B -- No --> C["Cold boot: all OFF, PIR ignored 30 s"]
  B -- Yes --> D["Bulb 1 ON at once"]
  C --> E["Wi-Fi, clock, dashboard"]
  D --> E
  E --> F["Read PIR and DHT11"]
  F --> G{"Manual mode?"}
  G -- Yes --> H["Fan and bulbs from dashboard"]
  G -- No --> I{"Motion in last 60 s?"}
  I -- Yes --> J["Set outputs: people from camera round, fan = max of people and temperature levels, bulbs follow people"]
  I -- No --> K["Room empty: fan, bulbs, camera OFF"]
  K --> L{"PIR LOW?"}
  L -- Yes --> M(["Deep sleep, wake on PIR HIGH"])
  L -- No --> F
  H --> N["Log and energy estimate"]
  J --> N
  N --> F
```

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

![Dot board layout](docs/images/smart_room_dot_board_layout.png)

### Safety

The bulbs run on **mains voltage**. Only the relay modules touch mains. Keep all mains wiring inside an
insulated enclosure, switch only the live (phase) wire, never touch wiring while it is plugged in, and
rehearse with a low-voltage lamp (12 V) first. This board carries low voltage only.

## Repository layout

```
firmware/
  smart_room_system/        main ESP32 firmware (PIR, DHT11, motor, relays, dashboard)
  esp32cam_stream/          ESP32-CAM MJPEG stream (falls back to RGB565 if no JPEG sensor)
  tests/
    smart_room_component_test/   PIR + motor driver + DC motor
    smart_room_all_in_one_test/  DHT11 + PIR + motor + relay bulb
    smart_room_output_test/      each relay and the fan one at a time (diagnose relay polarity)
pc_counter/
  person_counter.py         YOLOv8n person counter + live view, serves /count
docs/
  PIN_MAP.md
  images/                   block diagram, dot board layout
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

## Settings worth knowing

All are constants near the top of `firmware/smart_room_system/smart_room_system.ino`:

| Setting | Meaning |
|---|---|
| `NO_MOTION_TIMEOUT_MS` | Time without motion before sleeping (60 s for testing, 5 min for real use) |
| `RELAY_ACTIVE_LOW` | `true` if relays switch on with LOW (most modules) |
| `RELAY_OPEN_DRAIN` | `true` releases the pin for OFF; fixes 5 V relay modules that stay on when driven with 3.3 V |
| `CAM_PWR_ACTIVE_HIGH`, `CAM_SWITCH_ENABLED` | Polarity of the camera power switch, or disable it |
| `CAM_KEEP_ON` | Keep the camera powered while occupied (for demos and the live view) |
| `BULB_PINS` | Relay channels for bulbs; add pins for more bulbs |
| `T_LOW`, `T_MID`, `T_HIGH`, `DUTY_*` | Temperature bands and fan PWM duty |
| `BULB_W`, `FAN_W`, `CAM_W`, `ESP_W` | Wattages used for the energy estimate |

## Troubleshooting

- **Relays or motor ON at power-up:** upload `tests/smart_room_output_test` and check each output. Press `o` for open-drain mode and `p` to flip polarity. If relays are ON even with a blank sketch, the cause is wiring or the relay module (high-level trigger jumper, or a path to 5 V on the input lines), not the firmware.
- **Camera relay turns off by itself:** by design it switches off after each counting round and on a 40 s boot timeout. Set `CAM_KEEP_ON = true` to keep it on while occupied.
- **PIR triggers too easily:** use the two trimmer pots (sensitivity and time delay), set the jumper to H, and keep the PIR away from fan airflow and heat. Wait 30-60 s after power-up.
- **ESP32-CAM `0x106` / "JPEG not supported":** the board has a non-OV2640 sensor; the sketch falls back to RGB565 with software JPEG.
- **Dashboard or counter unreachable:** the ESP32, camera and PC must be on the same network, and some campus or guest Wi-Fi blocks device-to-device traffic. A phone hotspot is a simple workaround.

## Known issues

- On one hardware build the relay modules switched on as soon as the ESP32 was powered, even with an empty sketch, which points to the relay input wiring or module trigger type rather than the firmware. Diagnosis steps are in Troubleshooting.
- Dashboard login uses plain HTTP with basic authentication, so keep it on a trusted local network.
- Not implemented yet: cloud MQTT with TLS, Wi-Fi provisioning portal, OTA updates, hardware watchdog.

## License

MIT. See [LICENSE](LICENSE) and replace `<YOUR NAME>` with your name.
