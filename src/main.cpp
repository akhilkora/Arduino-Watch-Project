#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <time.h>

// ===================== EDIT THESE =====================
const char* WIFI_SSID     = "Asriya";
const char* WIFI_PASSWORD = "Copper#157";

const char* LATITUDE  = "41.8781";     // default = Chicago
const char* LONGITUDE = "-87.6298";
const char* TIMEZONE  = "CST6CDT,M3.2.0,M11.1.0";  // US Central w/ DST

int alarmHour = 7;     // 0-23  (alarm time, set in code)
int alarmMin  = 0;     // 0-59
// =====================================================

#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_ADDR     0x3C      // change to 0x3D if the screen stays blank
#define BUTTON_PIN    2         // button between D2 and GND
#define LED_PIN       3         // external LED (+resistor) on D3

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// ---- navigation ----
const int V_CLOCK = 0, V_MENU = 1, V_PAGE = 2;
int view = V_CLOCK;
int currentPage = 1;    // which content page when view==V_PAGE (1 weather..4 alarm)
int menuIndex = 0;      // highlighted item in the library
const char* menuNames[5] = {"Clock", "Weather", "Stopwatch", "Timer", "Alarm"};

// ---- weather ----
float g_tempF = 0.0;
int   g_code  = -1;
bool  g_haveWeather = false;
unsigned long lastWeatherFetch = 0;
const unsigned long WEATHER_INTERVAL = 10UL * 60UL * 1000UL;

// ---- button ----
int  lastButtonState = HIGH;
unsigned long pressStart = 0;
bool longFired = false;
const unsigned long DEBOUNCE_MS   = 50;
const unsigned long LONG_PRESS_MS = 600;

// ---- LED ----
unsigned long ledOffAt = 0;
const unsigned long BLINK_MS = 150;

// ---- stopwatch ----
bool          swRunning     = false;
unsigned long swAccumulated = 0;
unsigned long swStartMillis = 0;

// ---- timer ----
const int  timerPresets[] = {60, 180, 300, 600, 900, 1800};  // seconds
const int  NUM_TIMER_PRESETS = 6;
int   timerPresetIdx   = -1;
long  timerRemainingMs = 0;
bool  timerRunning     = false;
unsigned long timerEndMs     = 0;
unsigned long timerLastSetMs = 0;

// ---- alarm ----
bool alarmEnabled = false;
bool alarmFiredThisMinute = false;

// ---- global alert ----
bool alerting = false;
char alertMsg[16] = "";
unsigned long alertSince = 0;
const unsigned long ALERT_TIMEOUT = 60000UL;

// ---------- helpers ----------
unsigned long stopwatchElapsed() {
  unsigned long e = swAccumulated;
  if (swRunning) e += millis() - swStartMillis;
  return e;
}
void blinkLed() { digitalWrite(LED_PIN, HIGH); ledOffAt = millis() + BLINK_MS; }
void triggerAlert(const char* m) {
  strncpy(alertMsg, m, sizeof(alertMsg) - 1); alertMsg[sizeof(alertMsg) - 1] = 0;
  alerting = true; alertSince = millis();
}

String weatherText(int code) {
  if (code == 0) return "Clear";
  if (code == 1 || code == 2) return "Part cloudy";
  if (code == 3) return "Cloudy";
  if (code == 45 || code == 48) return "Fog";
  if (code >= 51 && code <= 57) return "Drizzle";
  if (code >= 61 && code <= 67) return "Rain";
  if (code >= 71 && code <= 77) return "Snow";
  if (code >= 80 && code <= 82) return "Showers";
  if (code >= 95) return "Storm";
  return "--";
}

void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http; http.setConnectTimeout(8000); http.setTimeout(8000);
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += LATITUDE; url += "&longitude="; url += LONGITUDE;
  url += "&current=temperature_2m,weather_code&temperature_unit=fahrenheit";
  if (!http.begin(client, url)) { Serial.println("http.begin failed"); return; }
  int httpCode = http.GET();
  Serial.printf("Weather HTTP: %d\n", httpCode);
  if (httpCode == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, http.getString())) {
      g_tempF = doc["current"]["temperature_2m"] | 0.0;
      g_code  = doc["current"]["weather_code"]   | -1;
      g_haveWeather = true;
      Serial.printf("Weather OK: %.1fF code %d\n", g_tempF, g_code);
    }
  }
  http.end();
}

// ---------- button actions ----------
void onTap() {
  blinkLed();
  if (view == V_CLOCK)      { view = V_MENU; menuIndex = 0; }
  else if (view == V_MENU)  { menuIndex = (menuIndex + 1) % 5; }
  else                      { view = V_MENU; menuIndex = currentPage; }   // page -> back to menu
  Serial.printf("Tap: view=%d menu=%d page=%d\n", view, menuIndex, currentPage);
}

void onHold() {
  blinkLed();
  if (view == V_MENU) {                          // pick highlighted item
    if (menuIndex == 0) view = V_CLOCK;
    else { currentPage = menuIndex; view = V_PAGE; }
    return;
  }
  if (view == V_PAGE) {                           // page action
    if (currentPage == 2) {                       // stopwatch
      unsigned long e = stopwatchElapsed();
      if (swRunning) { swAccumulated += millis() - swStartMillis; swRunning = false; }
      else if (e == 0) { swStartMillis = millis(); swRunning = true; }
      else swAccumulated = 0;
    } else if (currentPage == 3) {                // timer
      if (timerRunning) { timerRunning = false; timerRemainingMs = 0; timerPresetIdx = -1; timerLastSetMs = 0; }
      else {
        timerPresetIdx = (timerPresetIdx + 1) % NUM_TIMER_PRESETS;
        timerRemainingMs = (long)timerPresets[timerPresetIdx] * 1000L;
        timerLastSetMs = millis();
      }
    } else if (currentPage == 4) {                // alarm
      alarmEnabled = !alarmEnabled;
    }
  }
}

// ---------- screens ----------
void drawTimeScreen() {
  display.clearDisplay();
  struct tm t;
  char timeStr[16] = "--:--", dateStr[24] = "syncing...";
  if (getLocalTime(&t, 0)) {
    strftime(timeStr, sizeof(timeStr), "%I:%M %p", &t);
    strftime(dateStr, sizeof(dateStr), "%a %b %d", &t);
  }
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1); display.setCursor(0, 0);  display.print("CLOCK");
  display.setTextSize(2); display.setCursor(0, 18); display.print(timeStr);
  display.setTextSize(1); display.setCursor(0, 40); display.print(dateStr);
  display.setCursor(0, 56); display.print("Tap: open menu");
  display.display();
}

void drawMenu() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0); display.print("Tap:move  Hold:pick");
  for (int i = 0; i < 5; i++) {
    int y = 13 + i * 10;
    if (i == menuIndex) {
      display.fillRect(0, y - 1, SCREEN_WIDTH, 10, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    display.setCursor(3, y); display.print(menuNames[i]);
  }
  display.setTextColor(SSD1306_WHITE);
  display.display();
}

void drawWeatherScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1); display.setCursor(0, 0); display.print("WEATHER");
  if (g_haveWeather) {
    display.setTextSize(3); display.setCursor(0, 16);
    display.print((int)round(g_tempF)); display.print((char)247);
    display.setTextSize(1); display.setCursor(0, 42); display.print(weatherText(g_code));
  } else {
    display.setTextSize(1); display.setCursor(0, 24); display.print("Loading...");
  }
  display.setCursor(0, 56); display.print("Tap: back to menu");
  display.display();
}

void drawStopwatchScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1); display.setCursor(0, 0); display.print("STOPWATCH");
  unsigned long e = stopwatchElapsed();
  unsigned long tenths = (e / 100) % 10, totalS = e / 1000;
  char buf[16]; sprintf(buf, "%02u:%02u.%lu", (unsigned)(totalS/60), (unsigned)(totalS%60), tenths);
  display.setTextSize(2); display.setCursor(0, 18); display.print(buf);
  display.setTextSize(1); display.setCursor(0, 40);
  if (swRunning) display.print("RUNNING"); else if (e == 0) display.print("READY"); else display.print("STOPPED");
  display.setCursor(0, 56);
  if (swRunning) display.print("Hold:stop  Tap:back");
  else if (e == 0) display.print("Hold:start Tap:back");
  else display.print("Hold:reset Tap:back");
  display.display();
}

void drawTimerScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1); display.setCursor(0, 0); display.print("TIMER");
  long ms = timerRemainingMs < 0 ? 0 : timerRemainingMs;
  int totalS = ms / 1000;
  char buf[16]; sprintf(buf, "%02d:%02d", totalS / 60, totalS % 60);
  display.setTextSize(2); display.setCursor(0, 18); display.print(buf);
  display.setTextSize(1); display.setCursor(0, 40);
  if (timerRunning) display.print("RUNNING");
  else if (timerRemainingMs > 0 && timerLastSetMs != 0) {
    int left = 3 - (int)((millis() - timerLastSetMs) / 1000); if (left < 0) left = 0;
    display.print("Starts in "); display.print(left);
  } else display.print("READY");
  display.setCursor(0, 56);
  if (timerRunning) display.print("Hold:cancel Tap:back");
  else display.print("Hold:+time Tap:back");
  display.display();
}

void drawAlarmScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1); display.setCursor(0, 0); display.print("ALARM");
  char buf[16]; sprintf(buf, "%02d:%02d", alarmHour, alarmMin);
  display.setTextSize(2); display.setCursor(0, 18); display.print(buf);
  display.setTextSize(1); display.setCursor(0, 40); display.print(alarmEnabled ? "ON" : "OFF");
  display.setCursor(0, 56); display.print("Hold:on/off Tap:back");
  display.display();
}

void drawAlert() {
  display.clearDisplay();
  if ((millis() / 400) % 2 == 0) { display.setTextSize(2); display.setCursor(0, 16); display.print(alertMsg); }
  display.setTextSize(1); display.setCursor(0, 52); display.print("Press to dismiss");
  display.display();
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Wire.begin();
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LOW);

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found"); while (true) delay(10);
  }
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0); display.print("Connecting WiFi...");
  display.display();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 40) { delay(500); Serial.print("."); tries++; }
  Serial.println();
  Serial.print("IP: "); Serial.println(WiFi.localIP());

  configTzTime(TIMEZONE, "pool.ntp.org", "time.nist.gov");
  fetchWeather();
  lastWeatherFetch = millis();
}

void loop() {
  unsigned long wInterval = g_haveWeather ? WEATHER_INTERVAL : 15000UL;
  if (millis() - lastWeatherFetch >= wInterval) { fetchWeather(); lastWeatherFetch = millis(); }

  // timer auto-start + countdown (runs regardless of which view is shown)
  if (!timerRunning && timerRemainingMs > 0 && timerLastSetMs != 0 && millis() - timerLastSetMs >= 3000) {
    timerRunning = true; timerEndMs = millis() + timerRemainingMs; timerLastSetMs = 0;
  }
  if (timerRunning) {
    long rem = (long)(timerEndMs - millis());
    if (rem <= 0) { timerRunning = false; timerRemainingMs = 0; timerPresetIdx = -1; triggerAlert("TIME UP"); }
    else timerRemainingMs = rem;
  }

  // alarm check (fires from any view)
  {
    struct tm t;
    if (alarmEnabled && getLocalTime(&t, 0)) {
      bool match = (t.tm_hour == alarmHour && t.tm_min == alarmMin);
      if (match && !alarmFiredThisMinute) { alarmFiredThisMinute = true; triggerAlert("ALARM"); }
      if (!match) alarmFiredThisMinute = false;
    }
  }

  if (alerting && millis() - alertSince >= ALERT_TIMEOUT) alerting = false;

  // button: tap vs hold, any press dismisses an alert
  int reading = digitalRead(BUTTON_PIN);
  if (reading == LOW && lastButtonState == HIGH) {
    pressStart = millis(); longFired = false;
    if (alerting) { alerting = false; longFired = true; digitalWrite(LED_PIN, LOW); }
  }
  if (reading == LOW && !longFired && millis() - pressStart >= LONG_PRESS_MS) { onHold(); longFired = true; }
  if (reading == HIGH && lastButtonState == LOW) {
    unsigned long dur = millis() - pressStart;
    if (!longFired && dur >= DEBOUNCE_MS) onTap();
  }
  lastButtonState = reading;

  // LED
  if (alerting) digitalWrite(LED_PIN, ((millis() / 250) % 2) ? HIGH : LOW);
  else if (ledOffAt != 0 && millis() >= ledOffAt) { digitalWrite(LED_PIN, LOW); ledOffAt = 0; }

  // draw current view
  if (alerting)             drawAlert();
  else if (view == V_CLOCK) drawTimeScreen();
  else if (view == V_MENU)  drawMenu();
  else {
    if (currentPage == 1)      drawWeatherScreen();
    else if (currentPage == 2) drawStopwatchScreen();
    else if (currentPage == 3) drawTimerScreen();
    else                       drawAlarmScreen();
  }

  delay(20);
}