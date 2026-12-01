# IoT Based Landslide Detection and Alert System

An ESP32-based early-warning system that monitors soil saturation, rainfall, ground tilt and
vibration on a slope. It combines the readings into a risk score, warns people nearby with
LEDs and a buzzer, sends SMS alerts through a GSM module, and uploads live data to a
ThingSpeak cloud dashboard.

## Features

- **Multi-sensor monitoring:** soil moisture, rain, tilt (MPU6050) and ground vibration (SW-420)
- **Risk scoring:** three levels, **SAFE / WARNING / DANGER**, based on combined sensor thresholds
- **Local alarm:** green / yellow / red LEDs and a buzzer
- **SMS alert:** SIM800L sends an SMS when risk rises, with a 5-minute cooldown to avoid spam
- **Cloud dashboard:** readings uploaded to ThingSpeak every 20 seconds for remote monitoring
- **Tilt baseline:** the sensor's installation angle is measured at start-up, so only *changes* in tilt count

## Block Diagram

```
 Soil moisture ─┐
 Rain sensor  ──┤                ┌─► LEDs + Buzzer   (local alarm)
 MPU6050 tilt ──┼──►  ESP32  ────┼─► SIM800L GSM     (SMS alert)
 SW-420 vib.  ──┘                └─► Wi-Fi ─► ThingSpeak (cloud dashboard)
```

## Components

| Component | Qty | Purpose |
|---|---|---|
| ESP32 DevKit V1 | 1 | Main controller with Wi-Fi |
| Capacitive / resistive soil moisture sensor | 1 | Soil water saturation |
| Rain sensor module (FC-37 / YL-83) | 1 | Rainfall detection |
| MPU6050 accelerometer + gyro | 1 | Ground tilt / slope movement |
| SW-420 vibration sensor | 1 | Ground vibration |
| SIM800L GSM module + SIM card | 1 | SMS alerts |
| LEDs (green, yellow, red) + 220 Ω resistors | 3 | Status indication |
| Active buzzer | 1 | Audible alarm |
| 3.7–4.2 V Li-ion supply (for SIM800L) + 5 V supply | — | Power |

## Circuit Connections

| Module | Module pin | ESP32 pin |
|---|---|---|
| Soil moisture | AO | GPIO 34 |
| Rain sensor | AO | GPIO 35 |
| MPU6050 | SDA / SCL | GPIO 21 / GPIO 22 |
| SW-420 | DO | GPIO 27 |
| SIM800L | TXD / RXD | GPIO 16 (RX2) / GPIO 17 (TX2) |
| Green LED | + | GPIO 26 |
| Yellow LED | + | GPIO 32 |
| Red LED | + | GPIO 33 |
| Buzzer | + | GPIO 25 |

> The SIM800L needs its own 3.7–4.2 V supply that can deliver 2 A peaks. Do not power it from the ESP32's 3.3 V pin.

## How It Works

Every second the ESP32 reads all sensors and adds up a risk score:

| Condition | Points |
|---|---|
| Soil moisture > 70 % (or > 50 %) | +2 (or +1) |
| Rain board wetness > 60 % | +1 |
| Tilt change > 5° (or > 2°) | +3 (or +1) |
| Vibration > 10 pulses/s (or > 3) | +2 (or +1) |

- **Score 0–1 → SAFE:** green LED
- **Score 2–3 → WARNING:** yellow LED, short beep, SMS
- **Score ≥ 4 → DANGER:** red LED, continuous buzzer, SMS

Tilt carries the most weight because actual slope movement is the strongest sign of a landslide.

## ThingSpeak Fields

| Field | Data |
|---|---|
| field1 | Soil moisture (%) |
| field2 | Rain (%) |
| field3 | Tilt change (°) |
| field4 | Vibration (pulses/s) |
| field5 | Risk score |
| field6 | Risk level (0 = Safe, 1 = Warning, 2 = Danger) |

## Setup

1. Install the **Arduino IDE** and add ESP32 board support (Boards Manager → *esp32 by Espressif*).
2. Open `firmware/landslide_alert/landslide_alert.ino`.
3. Copy `secrets.example.h` to `secrets.h` in the same folder and fill in your Wi-Fi details, ThingSpeak write key and alert phone number.
4. Calibrate: note the raw soil and rain readings when dry and wet, then update `SOIL_DRY_RAW`, `SOIL_WET_RAW`, `RAIN_DRY_RAW` and `RAIN_WET_RAW`.
5. Select **ESP32 Dev Module**, choose the COM port, and upload.
6. Open the Serial Monitor at **115200 baud** to see live readings.

No extra libraries are needed. Wi-Fi, HTTPClient and Wire come with the ESP32 core.

## Project Structure

```
IoT-Landslide-Detection-Alert-System/
├── firmware/
│   └── landslide_alert/
│       ├── landslide_alert.ino     # Main program
│       └── secrets.example.h       # Template for Wi-Fi / API / phone settings
└── README.md
```

## Future Improvements

- Solar panel and battery for remote, off-grid installation
- LoRa link for hillside areas without mobile coverage
- Multiple sensor nodes along a slope reporting to one gateway
- Machine-learning prediction from historical ThingSpeak data

## Author

**Karan K**, B.E. Electronics and Communication Engineering, Hindusthan College of Engineering and Technology, Coimbatore
