// see https://github.com/monzel/YetAnotherInternetRadio/
// Adapted for PlatformIO / pioarduino (Arduino core 4.x, ESP32-audioI2S 4.x)
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h> // for HTTPS
#include <ArduinoJson.h>
#include <SPIFFS.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "Audio.h" // ESP32-audioI2S
#include <WiFiManager.h>
#include <Ticker.h>

// ---------- DISPLAY ----------
#define OLED_RESET 4
Adafruit_SSD1306 display(128, 64, &Wire, OLED_RESET);

// ---------- AUDIO (I2S) ----------
#define I2S_DOUT 26
#define I2S_BCLK 27
#define I2S_LRC 25
Audio audio;

// ---------- WI-FI (WiFiManager) ----------
const char *PORTAL_AP_NAME = "InternetRadio-Setup";
const char *PORTAL_AP_PASSWORD = ""; // min. 8 Characters, "" = open Hotspot
const char *DEVICE_HOSTNAME = "internetradio";
const unsigned long PORTAL_TIMEOUT_S = 180;                     // Hotspot terminates after 3 min
const unsigned long WIFI_LOST_RESTART_MS = 5UL * 60UL * 1000UL; // 5 min without WI-FI -> Restart
unsigned long wifiLostSinceMs = 0;
WiFiManager wm;
Ticker ledTicker;

// Intervals / Timeouts
const unsigned long WIFI_TRY_TIMEOUT_MS = 10000;    // Time per Try
const unsigned long WIFI_RETRY_INTERVAL_MS = 30000; // Wait until reconnect
const uint16_t HTTP_TIMEOUT_MS = 10000;             // max. wait time for HTTP

// ---------- Stations JSON (raw.githubusercontent) ----------
const char *STATIONS_JSON_URL = "https://raw.githubusercontent.com/monzel/YetAnotherInternetRadio/refs/heads/main/stations.json";

// ---------- Station structure ----------
struct Station
{
  String name;
  String stream;
  String imageUrl;
};
const int MAX_STATIONS = 40;
Station stations[MAX_STATIONS];
int stationCount = 0;
int currentIndex = 0;

// ---------- cache filename ----------
const char *CURRENT_IMAGE_PATH = "/current.bin";
String imageLocalPathOld(int index)
{
  return String("/img") + index + ".bin";
}

// ---------- rotary encoder pins (change if needed) ----------
const int ENCODER_CLK_PIN = 32; // CLK
const int ENCODER_DT_PIN = 33;  // DT
const unsigned long ENCODER_DEBOUNCE_MS = 5;

// ---------- LED pin ----------
const int LED_PIN = 15;
const unsigned long LED_BLINK_INTERVAL = 600; // ms

// ---------- audio callback (logging) ----------
void my_audio_info(Audio::msg_t m)
{
  Serial.printf("audio %s: %s\n", m.s, m.msg);
}

// ---------- state for wifi reconnect attempts ----------
unsigned long lastWifiAttemptMs = 0;
bool wifiEverConnected = false;
bool stationsLoaded = false;

// ---------- delete old cached images (called at startup) ----------
void deleteAllOldCaches()
{
  for (int i = 0; i < MAX_STATIONS; ++i)
  {
    String p = imageLocalPathOld(i);
    if (SPIFFS.exists(p))
    {
      SPIFFS.remove(p);
      Serial.printf("Removed legacy cache %s\n", p.c_str());
    }
  }
  if (SPIFFS.exists(CURRENT_IMAGE_PATH))
  {
    SPIFFS.remove(CURRENT_IMAGE_PATH);
    Serial.println("Removed existing current.bin");
  }
}

// ---------- draw WiFi icon with progressive waves ----------
// waves: 0..3 (0=no arcs, only small dot; 1=inner arc; 2=inner+middle; 3=all three)
void drawWiFiSplash(const char *ssid, int waves)
{
  display.clearDisplay();

  const int cx = 64;
  const int cy = 20; // center for circles (arcs will be top-half)
  // Radii for waves (inner->outer)
  const int r1 = 8;
  const int r2 = 14;
  const int r3 = 20;

  // draw arcs by drawing full circles (we'll mask lower half later)
  if (waves >= 3)
    display.drawCircle(cx, cy, r3, WHITE);
  if (waves >= 2)
    display.drawCircle(cx, cy, r2, WHITE);
  if (waves >= 1)
    display.drawCircle(cx, cy, r1, WHITE);

  // mask lower half to leave semicircles (top halves)
  display.fillRect(0, cy, 128, 64 - cy, BLACK);

  // small filled "dot" under the arcs
  display.fillCircle(cx, cy + 18, 3, WHITE);

  // SSID text centered below
  String s = String(ssid);
  if ((int)s.length() > 20)
    s = s.substring(0, 20) + "..";
  int tw = s.length() * 6;
  int tx = max(0, (128 - tw) / 2);
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(tx, 52);
  display.print(s);

  display.display();
}

// ---------- LED helpers ----------
void ledBlinkStart(float intervalSeconds)
{
  ledTicker.attach(intervalSeconds, []()
                   {
    static bool on = false;
    on = !on;
    digitalWrite(LED_PIN, on ? HIGH : LOW); });
}
void ledSteadyOn()
{
  ledTicker.detach();
  digitalWrite(LED_PIN, HIGH);
}

// ---------- display: setup instructions while portal is open ----------
void drawPortalScreen()
{
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println("WIFI Setup:");
  display.setCursor(0, 14);
  display.println("1. Connect Phone to:");
  display.setCursor(0, 26);
  display.println(PORTAL_AP_NAME);
  display.setCursor(0, 38);
  display.print("PW: ");
  display.println(PORTAL_AP_PASSWORD[0] ? PORTAL_AP_PASSWORD : "(none)");
  display.setCursor(0, 52);
  display.println("2. 192.168.4.1");
  display.display();
}

// ---------- boot: saved WiFi, otherwise setup portal ----------
bool connectWifiWithPortal()
{
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  wm.setHostname(DEVICE_HOSTNAME);
  wm.setConnectTimeout(WIFI_TRY_TIMEOUT_MS / 1000);
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  wm.setAPCallback([](WiFiManager *)
                   {
    Serial.printf("Setup portal open: WIFI '%s' -> http://192.168.4.1\n", PORTAL_AP_NAME);
    ledBlinkStart(0.1);
    drawPortalScreen(); });

  String saved = wm.getWiFiSSID(true);
  Serial.printf("Connecting to saved WiFi '%s' ...\n", saved.c_str());
  drawWiFiSplash(saved.length() ? saved.c_str() : "WIFI", 3);
  ledBlinkStart(LED_BLINK_INTERVAL / 1000.0f);

  bool ok = wm.autoConnect(PORTAL_AP_NAME, PORTAL_AP_PASSWORD[0] ? PORTAL_AP_PASSWORD : nullptr);
  ledSteadyOn();
  lastWifiAttemptMs = millis();

  if (ok)
  {
    WiFi.setSleep(false);
    Serial.printf("Connected to '%s' (IP: %s, RSSI %d dBm)\n",
                  WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
    drawWiFiSplash(WiFi.SSID().c_str(), 3);
    delay(700);
    wifiEverConnected = true;
  }
  else
  {
    Serial.println("No WiFi (portal timed out) - restarting ...");
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(10, 24);
    display.println("No WiFi");
    display.setCursor(10, 36);
    display.println("Restart ...");
    display.display();
    delay(1500);
    ESP.restart();
  }
  return ok;
}

// ---------- runtime: silent reconnect with saved credentials (no portal) ----------
bool reconnectWifi()
{
  String ssid = wm.getWiFiSSID(true);
  Serial.printf("Reconnecting to '%s' ...\n", ssid.c_str());
  ledBlinkStart(LED_BLINK_INTERVAL / 1000.0f);
  WiFi.reconnect();

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_TRY_TIMEOUT_MS)
  {
    int waves = min(3, (int)((millis() - start) / 500));
    drawWiFiSplash(ssid.c_str(), waves);
    delay(120);
  }
  ledSteadyOn();
  lastWifiAttemptMs = millis();

  if (WiFi.status() == WL_CONNECTED)
  {
    WiFi.setSleep(false);
    Serial.printf("Reconnected (IP: %s)\n", WiFi.localIP().toString().c_str());
    return true;
  }
  display.clearDisplay();
  display.display();
  return false;
}

// ---------- fetchStations ----------
void fetchStations()
{
  if (WiFi.status() != WL_CONNECTED)
  {
    Serial.println("Not connected");
    return;
  }
  NetworkClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  Serial.println("Loading station list ...");
  if (!http.begin(client, STATIONS_JSON_URL))
  {
    Serial.println("http.begin() failed");
    return;
  }
  int httpCode = http.GET();
  Serial.printf("stations.json HTTP code: %d\n", httpCode);
  if (httpCode != HTTP_CODE_OK)
  {
    Serial.printf("Failed to GET stations.json, code: %d (%s)\n", httpCode, http.errorToString(httpCode).c_str());
    http.end();
    return;
  }
  String payload = http.getString();
  http.end();
  Serial.printf("stations.json: %u bytes\n", (unsigned)payload.length());

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload);
  if (err)
  {
    Serial.print("JSON parse failed: ");
    Serial.println(err.c_str());
    return;
  }
  JsonArray arr = doc.as<JsonArray>();
  stationCount = 0;
  for (JsonObject obj : arr)
  {
    if (stationCount >= MAX_STATIONS)
      break;
    stations[stationCount].name = obj["name"].as<String>();
    stations[stationCount].stream = obj["stream"].as<String>();
    stations[stationCount].imageUrl = obj["image"].as<String>();
    stationCount++;
  }
  Serial.printf("Loaded %d stations\n", stationCount);
  stationsLoaded = (stationCount > 0);
}

// ---------- download image and write to /current.bin (overwrite) ----------
bool downloadImageToCurrent(int index)
{
  if (index < 0 || index >= stationCount)
    return false;
  if (WiFi.status() != WL_CONNECTED)
  {
    Serial.println("No WiFi - cannot download image.");
    return false;
  }
  String url = stations[index].imageUrl;
  if (url.length() < 8)
  {
    Serial.println("No image URL provided.");
    return false;
  }
  Serial.printf("Downloading image %d from: %s\n", index, url.c_str());

  NetworkClientSecure secureClient;
  NetworkClient plainClient;
  secureClient.setInsecure();
  bool isHttps = url.startsWith("https://");

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  bool begun = isHttps ? http.begin(secureClient, url) : http.begin(plainClient, url);
  if (!begun)
  {
    Serial.println("Image http.begin() failed");
    return false;
  }
  int httpCode = http.GET();
  if (httpCode != HTTP_CODE_OK)
  {
    Serial.printf("Image download failed, http code: %d\n", httpCode);
    http.end();
    if (SPIFFS.exists(CURRENT_IMAGE_PATH))
      SPIFFS.remove(CURRENT_IMAGE_PATH);
    return false;
  }

  File file = SPIFFS.open(CURRENT_IMAGE_PATH, FILE_WRITE);
  if (!file)
  {
    Serial.println("Failed to open current.bin for writing");
    http.end();
    return false;
  }

  WiFiClient *stream = http.getStreamPtr();
  uint8_t buffer[256];
  int contentLength = http.getSize();
  Serial.printf("Content-Length: %d\n", contentLength);

  unsigned long dlStart = millis();
  while (http.connected() && (contentLength > 0 || contentLength == -1))
  {
    if (millis() - dlStart > HTTP_TIMEOUT_MS)
    {
      Serial.println("Image download timeout");
      break;
    }
    size_t size = stream->available();
    if (size)
    {
      int c = stream->readBytes(buffer, ((size > sizeof(buffer)) ? sizeof(buffer) : size));
      file.write(buffer, c);
      if (contentLength > 0)
        contentLength -= c;
    }
    delay(1);
  }
  file.close();
  http.end();

  // basic validation
  File f = SPIFFS.open(CURRENT_IMAGE_PATH, FILE_READ);
  if (!f)
  {
    Serial.println("Downloaded but cannot reopen file.");
    return false;
  }
  size_t sz = f.size();
  f.close();
  const size_t EXPECTED = 128 * 64 / 8;
  if (sz < EXPECTED)
  {
    Serial.printf("Downloaded image too small (%u bytes). Expected %u. Removing.\n", (unsigned)sz, (unsigned)EXPECTED);
    SPIFFS.remove(CURRENT_IMAGE_PATH);
    return false;
  }
  Serial.printf("Saved image to %s (%u bytes)\n", CURRENT_IMAGE_PATH, (unsigned)sz);
  return true;
}

// ---------- showImage (reads /current.bin and draws it) ----------
void showCurrentImage()
{
  if (!SPIFFS.exists(CURRENT_IMAGE_PATH))
  {
    display.clearDisplay();
    display.display();
    Serial.println("No current.bin to display -> blank screen.");
    return;
  }
  File f = SPIFFS.open(CURRENT_IMAGE_PATH, FILE_READ);
  if (!f)
  {
    Serial.println("Failed to open current.bin for reading.");
    return;
  }
  const size_t EXPECTED = 128 * 64 / 8;
  if (f.size() < EXPECTED)
  {
    Serial.printf("Warning: current.bin too small (%u bytes). Expected %u\n", (unsigned)f.size(), (unsigned)EXPECTED);
    f.close();
    SPIFFS.remove(CURRENT_IMAGE_PATH);
    display.clearDisplay();
    display.display();
    return;
  }

  static uint8_t bitmap[128 * 64 / 8];
  size_t toRead = min((size_t)f.size(), EXPECTED);
  f.read(bitmap, toRead);
  f.close();

  display.clearDisplay();
  display.drawBitmap(0, 0, bitmap, 128, 64, WHITE);
  display.display();
  Serial.println("Displayed current.bin");
}

// ---------- playStation (stop current -> download image -> show image -> play stream) ----------
void playStation(int index)
{
  if (index < 0 || index >= stationCount)
    return;
  Serial.printf("Switching to station %d: %s\n", index, stations[index].name.c_str());

  // stop current playback
  audio.stopSong();

  // ensure only single cache exists
  if (SPIFFS.exists(CURRENT_IMAGE_PATH))
  {
    SPIFFS.remove(CURRENT_IMAGE_PATH);
    Serial.println("Removed previous current.bin before new download");
  }

  // try to download new image (if possible)
  bool ok = downloadImageToCurrent(index);
  if (ok)
  {
    showCurrentImage();
  }
  else
  {
    display.clearDisplay();
    display.display();
  }

  // start stream (even if image failed)
  Serial.printf("Connecting to stream: %s\n", stations[index].stream.c_str());
  audio.connecttohost(stations[index].stream.c_str());
}

// ---------- setup ----------
void setup()
{
  Serial.begin(115200);
  Serial.setTimeout(10);
  delay(100);

  Serial.printf("\nArduino-ESP32 Core %d.%d.%d | ESP-IDF %s\n",
                ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR,
                ESP_ARDUINO_VERSION_PATCH, ESP.getSdkVersion());
  Serial.printf("PSRAM: %u bytes, free heap: %u bytes\n",
                (unsigned)ESP.getPsramSize(), (unsigned)ESP.getFreeHeap());

  Audio::audio_info_callback = my_audio_info;

  // SPIFFS
  if (!SPIFFS.begin(true))
  {
    Serial.println("SPIFFS Mount failed!");
  }
  else
  {
    Serial.println("SPIFFS mounted.");
  }

  // Display init
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C))
  {
    Serial.println("SSD1306 allocation failed");
    while (1)
      ;
  }
  display.clearDisplay();
  display.display();

  // LED pin init - default steady ON
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);

  // delete old caches so we start clean
  deleteAllOldCaches();

  // Encoder pins
  pinMode(ENCODER_CLK_PIN, INPUT_PULLUP);
  pinMode(ENCODER_DT_PIN, INPUT_PULLUP);

  Serial.println("Audio init ...");
  audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT);
  audio.setVolume(11); // 0..21
  Serial.println("Audio init done.");

  // Connect to saved WiFi, otherwise open setup portal
  Serial.println("Attempting to connect to configured WiFi networks...");
  bool connected = connectWifiWithPortal();

  if (connected)
  {
    // fetch stations and start automatic first station if available
    fetchStations();
    if (stationsLoaded)
    {
      currentIndex = 0;
      if (downloadImageToCurrent(currentIndex))
      {
        showCurrentImage();
      }
      else
      {
        // blank display if image failed
        display.clearDisplay();
        display.display();
      }
      // start playback
      Serial.printf("Auto-playing first station: %s (%s)\n",
                    stations[currentIndex].name.c_str(), stations[currentIndex].stream.c_str());
      audio.connecttohost(stations[currentIndex].stream.c_str());
    }
    else
    {
      Serial.println("No stations loaded after WiFi connect.");
      display.clearDisplay();
      display.display();
    }
    // ensure LED steady ON after successful connect
    digitalWrite(LED_PIN, HIGH);
  }
  else
  {
    Serial.println("No WiFi networks available at startup. Starting offline (display blank).");
    display.clearDisplay();
    display.display();
    // LED remains steady ON (not blinking)
    digitalWrite(LED_PIN, HIGH);
  }
  Serial.println("Setup finished.");
}

// ---------- encoder state for polling ----------
int lastClkState = HIGH;
unsigned long lastEncoderChangeMs = 0;

// ---------- loop ----------
void loop()
{
  // The audio.loop() must be called frequently
  audio.loop();

  static unsigned long lastDiag = 0;
  if (millis() - lastDiag > 5000)
  {
    lastDiag = millis();
    Serial.printf("[diag] RSSI %d dBm | heap %u | PSRAM free %u\n",
                  WiFi.RSSI(), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
  }

  // ---- encoder polling (handle rotation) ----
  int clkState = digitalRead(ENCODER_CLK_PIN);
  unsigned long now = millis();
  if (clkState != lastClkState)
  {
    if (now - lastEncoderChangeMs > ENCODER_DEBOUNCE_MS)
    {
      if (lastClkState == HIGH && clkState == LOW)
      {
        int dtState = digitalRead(ENCODER_DT_PIN);
        if (dtState != clkState)
        {
          // clockwise
          if (stationCount > 0)
          {
            currentIndex = (currentIndex + 1) % stationCount;
            playStation(currentIndex);
          }
        }
        else
        {
          // counter-clockwise
          if (stationCount > 0)
          {
            currentIndex = (currentIndex - 1 + stationCount) % stationCount;
            playStation(currentIndex);
          }
        }
        lastEncoderChangeMs = now;
      }
    }
    lastClkState = clkState;
  }

  // ---- periodic WiFi reconnect attempts if disconnected ----
  if (WiFi.status() == WL_CONNECTED)
  {
    wifiLostSinceMs = 0; // connection established
  }
  else
  {
    if (wifiLostSinceMs == 0)
      wifiLostSinceMs = millis();

    // too long without WiFi -> restart (connection process incl. hotspot runs again)
    if (millis() - wifiLostSinceMs > WIFI_LOST_RESTART_MS)
    {
      Serial.println("WiFi lost for too long - restarting ...");
      delay(200);
      ESP.restart();
    }

    if (millis() - lastWifiAttemptMs > WIFI_RETRY_INTERVAL_MS)
    {
      Serial.println("WiFi disconnected - trying to reconnect...");
      bool got = reconnectWifi();
      if (got)
      {
        Serial.println("WiFi reconnected.");
        wifiLostSinceMs = 0;
        // if no stations loaded yet, fetch them and autoplay first
        if (!stationsLoaded)
        {
          fetchStations();
          if (stationsLoaded)
          {
            currentIndex = 0;
            if (downloadImageToCurrent(currentIndex))
              showCurrentImage();
            audio.connecttohost(stations[currentIndex].stream.c_str());
            Serial.printf("Auto-playing first station after reconnect: %s\n", stations[currentIndex].name.c_str());
          }
        }
        else
        {
          // stations are already loaded; try to restore current image and stream
          if (downloadImageToCurrent(currentIndex))
            showCurrentImage();
          audio.connecttohost(stations[currentIndex].stream.c_str());
          Serial.printf("Reconnected - restarted stream: %s\n", stations[currentIndex].name.c_str());
        }
      }
      else
      {
        Serial.println("Reconnect attempt failed.");
      }
      // ensure LED steady ON after attempt
      digitalWrite(LED_PIN, HIGH);
    }
  }
  // serial controls (fallback)
  if (Serial.available())
  {
    String in = Serial.readStringUntil('\n');
    in.trim();
    if (in.length() == 0)
      return;
    char c = in.charAt(0);
    if (c == 'n')
    {
      if (stationCount > 0)
      {
        currentIndex = (currentIndex + 1) % stationCount;
        playStation(currentIndex);
      }
    }
    else if (c == 'p')
    {
      if (stationCount > 0)
      {
        currentIndex = (currentIndex - 1 + stationCount) % stationCount;
        playStation(currentIndex);
      }
    }
    else if (c == 'w')
    {
      Serial.println("Clearing saved WiFi and restarting ...");
      wm.resetSettings();
      delay(500);
      ESP.restart();
    }
  }

  delay(1);
}