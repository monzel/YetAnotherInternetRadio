# YetAnotherInternetRadio (WebRadio)

I wanted to build a simple yet capable webradio that feels more like a standard FM radio than a typical internet radio.
It only displays the logo of the station. There is no information about the artist or song.
The Wi-Fi is set up once via your phone, after that the radio connects automatically.
Once the connection is successful, the knob can be used to go forward or backward through the stations.
That's it, no more features, pretty simple. :)

## Libraries
- [ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S) for audio
- [WiFiManager](https://github.com/tzapu/WiFiManager) for the Wi-Fi setup
- [ArduinoJson](https://arduinojson.org/) for the station list
- Adafruit SSD1306 / Adafruit GFX for the display

PlatformIO downloads all of them automatically.

## How To
1. Build the hardware as shown below.
2. Install [VS Code](https://code.visualstudio.com/) with the [PlatformIO](https://platformio.org/) extension.
3. Open the `Platformio` folder of this repository in VS Code.
4. Optional: adjust the pins in `src/main.cpp` so they match your build.
5. Optional: create your own `stations.json`, upload it somewhere (for example on GitHub) and change `STATIONS_JSON_URL` in `src/main.cpp` to your link.
6. Click **Upload** (arrow icon in the PlatformIO toolbar).
   The first build takes 10–20 minutes, because some ESP32 libraries are recompiled with optimized network settings. After that, builds are fast.

The old Arduino IDE version (`Radio.ino`) is still available in the branch [`arduino-ide`](https://github.com/monzel/YetAnotherInternetRadio/tree/arduino-ide). *Please note that some stations (especially HTTPS/HLS streams) cannot be played with this version due to insufficient memory.*

## Wi-Fi Setup
On the first start (or if the saved Wi-Fi cannot be reached), the radio opens its own hotspot:

1. Connect your phone to the Wi-Fi **InternetRadio-Setup**.
2. A setup page opens automatically (otherwise open http://192.168.4.1 in your browser).
3. Select your Wi-Fi, enter the password and save.

The radio restarts and connects. The display shows these steps while the hotspot is open.
The hotspot closes after 3 minutes. If no Wi-Fi was configured, the radio restarts and tries again.

By default the hotspot is open. To protect it with a password, set `PORTAL_AP_PASSWORD` in `src/main.cpp` (min. 8 characters).

## LED
| LED | Meaning |
|---|---|
| slow blinking | connecting to Wi-Fi |
| fast blinking | setup hotspot is open |
| steady on | connected |

## Serial Commands
Via the serial monitor (115200 baud):

| Command | Action |
|---|---|
| `n` | next station |
| `p` | previous station |
| `w` | delete saved Wi-Fi and restart (setup hotspot opens) |

## Stations
On every startup, the stations are fetched via the _stations.json_ in this repository (max. 40 stations).
In this JSON file, there is the name (for overview purposes), the streaming link, and a link to the logo of the station in the _/images_ folder:

```json
[
  {
    "name": "Station name",
    "stream": "http://example.com/stream.mp3",
    "image": "https://raw.githubusercontent.com/.../images/station.bin"
  }
]
```

The logos are in a 128 x 64 pixel _.bin_ format (1 bit per pixel, 1024 bytes). I used this really cool tool to convert normal images (_.jpeg, .png, …_) into _.bin_: https://javl.github.io/image2cpp/
Of course, the JSON can be changed to a different one.

## Hardware
- ESP32 Wrover Dev Cam (Microcontroller with PSRAM)
- PCM5102MK 2.0 (Digital Audio Converter)
- KY-040 (Rotary Encoder)
- 0.96" 4-pin OLED Display (SSD1306, I2C)
- 330 Ω resistor
- 10 kΩ resistor
- DC-DC Buck Step-Down Converter
- Cables, of course
- An old radio with integrated amplifier
- Ground Loop Isolator

Every old radio with a turning knob and an AUX input can work.
I used a broken _Sangean WR-11_ where the AUX still worked.

![s-l500](https://github.com/user-attachments/assets/2187e7cc-1f20-4c8a-bca6-7f615675cf18)

I added the _RadioConnector.stl_. You can print it using a 3D-Printer and use it to physically connect the KY-040 (Rotary Encoder) to the knob of the radio.

## Pinout
| ESP32 | Connected to |
|---|---|
| GPIO 26 | PCM5102 DIN |
| GPIO 27 | PCM5102 BCK |
| GPIO 25 | PCM5102 LCK |
| GPIO 32 | KY-040 CLK |
| GPIO 33 | KY-040 DT |
| GPIO 15 | LED (via 330 Ω) |
| GPIO 21 | OLED SDA |
| GPIO 22 | OLED SCL |

## Electronics
When using this setup and connecting the step-down converter, there is audible noise in the sound (ground loop).
This can be fixed with a _Ground Loop Isolator_ connected to the AUX cable.

<img width="3000" height="2596" alt="circuit_image" src="https://github.com/user-attachments/assets/7c50c69c-9573-4c87-bad7-169756cb9f4e" />