# SpectroGuard Cloud

Cloud platform for monitoring and analysing medicine scans from the SpectroGuard sensing prototype.

**Team:** Kishan Bhat Kumble (1RV24CS131), Chiranthan NV (1RV24CS070), Kartik Kaul (1RV24CS122), Kanan Jethwani (1RV24CS118)
Department of Computer Science and Engineering, RV College of Engineering, Bengaluru

## Architecture

```
ESP32 + TCS34725 (UV / IR illumination)
        │  Wi-Fi, HTTPS REST
        ▼
Firebase Realtime Database ──► Web dashboard (hosted on Vercel)
  /drug_references/<drug>        • live KPIs, scan inspector, trends
  /scans/<scan_id>               • scan history, filters, CSV export
                                 • reference profiles + integrity checks
```

1. The ESP32 fetches the reference profile for the selected medicine from `/drug_references/<drug>`.
2. It takes 10 UV and 10 IR readings, averages them, and classifies the tablet with a nearest-centroid rule.
3. The result is written to `/scans/<scan_id>`.
4. The dashboard reads both paths over the Firebase REST API and refreshes every 10 seconds.

## Data model

**`/drug_references/<drug>`**

| Field | Meaning |
|---|---|
| `genuine_uv_avg`, `genuine_ir_avg` | Mean UV / IR reading of genuine samples |
| `genuine_uv_std`, `genuine_ir_std` | Standard deviation of genuine samples |
| `fake_uv_avg`, `fake_ir_avg` | Mean UV / IR reading of fake samples |
| `fake_uv_std`, `fake_ir_std` | Standard deviation of fake samples |
| `genuine_count`, `fake_count` | Number of calibration samples |
| `uv_separation_pct`, `ir_separation_pct` | Separation between genuine and fake means |

**`/scans/<scan_id>`**

| Field | Meaning |
|---|---|
| `drug` | Medicine key |
| `result` | `genuine` or `fake` |
| `confidence` | Classification confidence (%) |
| `uv_c`, `ir_c` | Averaged clear-channel reading under UV / IR |
| `ref_gen_uv`, `ref_gen_ir`, `ref_fake_uv`, `ref_fake_ir` | Reference values used for this scan |
| `timestamp` | Device-side timestamp |

## Repository layout

```
index.html                         Web dashboard (static, no build step)
firmware/SpectroGuard/SpectroGuard.ino   ESP32 firmware
```

## Running the dashboard

Open `index.html` in a browser, or deploy the repository to Vercel as a static site (framework preset: **Other**, no build command).

## Flashing the firmware

1. Arduino IDE with the ESP32 board package; board: **ESP32 Dev Module**.
2. Libraries: ArduinoJson, Adafruit TCS34725, Adafruit SSD1306, Adafruit GFX.
3. Set `WIFI_SSID`, `WIFI_PASSWORD` and `CURRENT_DRUG` at the top of the sketch.
4. Upload, open the Serial Monitor at 115200 baud, press Enter to scan.

## Tech stack

ESP32 · Firebase Realtime Database · HTML / CSS / JavaScript · Chart.js · Vercel

## Cloud security model

| Identity | How it authenticates | What it can do (enforced by `database.rules.json`) |
|---|---|---|
| **admin** | Email/password or Google (Firebase Auth) | Read all data, change user roles, edit references, delete scans, export CSV |
| **viewer** | Email/password or Google | Read scans and references |
| **device** (ESP32) | `accounts:signInWithPassword` → 1-hour ID token sent as `?auth=` | Read references, **append** new scans only |
| **pending** | Self sign-up | Nothing until an admin assigns a role |
| anonymous | — | Nothing (`permission denied`) |

Roles live at `/users/<uid>/role`. Users can write their own profile (email, name, last login) but never their own role.

**Scan integrity rules:** scans are append-only (cannot be edited once written); `uv_c`/`ir_c` must be numbers in sensor range; `result` must be genuine/fake/unknown; `drug` must exist in `/drug_references`; `deviceUid` must equal the authenticated device; `ts` must equal the Firebase server time; unknown fields are rejected.

**Realtime:** the dashboard uses Firebase SDK WebSocket listeners (`onValue`) instead of polling; new scans are pushed to every open dashboard, and the "Cloud → screen" KPI measures server-write-to-render latency using the server clock offset.

## Remote scanning & device presence

- **`/devices/esp32-01`**: the ESP32 sends a heartbeat every 20 s (`lastSeen` = server timestamp, state, Wi-Fi RSSI, uptime). The dashboard shows the device **online** if it was seen in the last 60 s.
- **`/commands/esp32-01/request`**: an **admin** presses *Run scan*, which writes `{id, requestedBy, ts}`. Rules make sure only admins can do this and `requestedBy` is their own uid.
- The ESP32 polls the request every 2 s. When it sees a new id, it scans and reports progress on **`/commands/esp32-01/status`** (`scanning` → `done` with the new scan id). Only the device role may write status.
- On power-up the device ignores any command left over from before it booted.
