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
const char* TIMEZONE  = "CST6CDT,M3.2.0,M11.1.0";

const char* TIMEZONE2 = "GMT0BST,M3.5.0/1,M10.5.0";    // London
const char* CITY2     = "LONDON";

int  cdYear = 2027, cdMonth = 1, cdDay = 1;
const char* cdLabel = "NEW YEAR";

const int POMO_WORK = 25, POMO_SHORT = 5, POMO_LONG = 15, POMO_LONG_EVERY = 4;

const unsigned long SLEEP_TIMEOUT = 120000UL;  // idle time before display sleeps (ms)
// =====================================================

#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_ADDR     0x3C
#define BUTTON_PIN    2
#define LED_PIN       3

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// ---- navigation ----
const int V_CLOCK = 0, V_MENU = 1, V_PAGE = 2;
int view = V_CLOCK;
int currentPage = 1;
int menuIndex = 0;
const int MENU_COUNT = 10;
const char* menuNames[MENU_COUNT] = {
  "CLOCK", "WEATHER", "FORECAST", "WORLD CLOCK", "STOPWATCH",
  "TIMER", "POMODORO", "COUNTDOWN", "SYSTEM", "SETTINGS"
};

// ---- sleep / wallpaper ----
bool asleep = false;
bool onWallpaper = false;

// ---- settings ----
bool use24h = false;
const int BRIGHT_LEVELS[3] = {1, 90, 255};
int brightIdx = 2;
unsigned long lastInteraction = 0;

// ---- weather ----
bool  g_haveWeather = false;
float g_tempF = 0, g_feelsF = 0, g_windMph = 0, g_uv = 0;
int   g_humidity = 0, g_code = -1;
float g_hiF[3] = {0,0,0}, g_loF[3] = {0,0,0};
char  g_sunrise[8] = "--:--", g_sunset[8] = "--:--";
unsigned long lastWeatherFetch = 0;
const unsigned long WEATHER_INTERVAL = 10UL * 60UL * 1000UL;

// ---- button ----
int  lastButtonState = HIGH;
unsigned long pressStart = 0;
bool longFired = false;
const unsigned long DEBOUNCE_MS = 50, LONG_PRESS_MS = 600;

// ---- LED ----
unsigned long ledOffAt = 0;
const unsigned long BLINK_MS = 150;

// ---- stopwatch ----
bool swRunning = false;
unsigned long swAccumulated = 0, swStartMillis = 0;

// ---- timer ----
const int timerPresets[] = {60, 180, 300, 600, 900, 1800};
const int NUM_TIMER_PRESETS = 6;
int  timerPresetIdx = -1;
long timerRemainingMs = 0, timerTotalMs = 0;
bool timerRunning = false;
unsigned long timerEndMs = 0, timerLastSetMs = 0;

// ---- pomodoro ----
int  pomoPhase = 0;
int  pomoSession = 0;
long pomoRemainingMs = 0, pomoTotalMs = 0;
unsigned long pomoEndMs = 0;

// ---- alert ----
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

void goToSleep() { display.ssd1306_command(SSD1306_DISPLAYOFF); asleep = true; onWallpaper = false; }
void wakeDisplay() { display.ssd1306_command(SSD1306_DISPLAYON); asleep = false; }

void triggerAlert(const char* m) {
  strncpy(alertMsg, m, sizeof(alertMsg) - 1); alertMsg[sizeof(alertMsg) - 1] = 0;
  alerting = true; alertSince = millis(); lastInteraction = millis();
  if (asleep) wakeDisplay();
  onWallpaper = false;
}
void applyBrightness() {
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(BRIGHT_LEVELS[brightIdx]);
}
void fmtClock(const struct tm& t, char* out, size_t n) {
  strftime(out, n, use24h ? "%H:%M" : "%I:%M", &t);
}
void timeInZone(const char* tz, char* out, size_t n) {
  time_t now = time(nullptr);
  setenv("TZ", tz, 1); tzset();
  struct tm t; localtime_r(&now, &t);
  strftime(out, n, use24h ? "%H:%M" : "%I:%M %p", &t);
  setenv("TZ", TIMEZONE, 1); tzset();
}

// ---- HUD chrome ----
void drawCorners() {
  int L = 5;
  display.drawFastHLine(0,0,L,SSD1306_WHITE); display.drawFastVLine(0,0,L,SSD1306_WHITE);
  display.drawFastHLine(SCREEN_WIDTH-L,0,L,SSD1306_WHITE); display.drawFastVLine(SCREEN_WIDTH-1,0,L,SSD1306_WHITE);
  display.drawFastHLine(0,SCREEN_HEIGHT-1,L,SSD1306_WHITE); display.drawFastVLine(0,SCREEN_HEIGHT-L,L,SSD1306_WHITE);
  display.drawFastHLine(SCREEN_WIDTH-L,SCREEN_HEIGHT-1,L,SSD1306_WHITE); display.drawFastVLine(SCREEN_WIDTH-1,SCREEN_HEIGHT-L,L,SSD1306_WHITE);
}
void drawWifiIcon() {
  bool up = (WiFi.status() == WL_CONNECTED);
  int x = 104, base = 9;
  for (int i = 0; i < 3; i++) {
    int h = 3 + i * 2;
    if (up) display.fillRect(x+i*4, base-h, 3, h, SSD1306_WHITE);
    else    display.drawRect(x+i*4, base-h, 3, h, SSD1306_WHITE);
  }
}
void drawHeader(const char* title) {
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(7, 1); display.print(title);
  display.drawFastHLine(0, 11, SCREEN_WIDTH, SSD1306_WHITE);
  drawWifiIcon();
}
void drawFooter(const char* txt) {
  display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(7, 55); display.print(txt);
}

// white text with a black halo, so it stays readable over busy graphics
void drawOutlinedText(int x, int y, int size, const char* txt) {
  display.setTextSize(size);
  display.setTextColor(SSD1306_BLACK);
  for (int dx = -1; dx <= 1; dx++)
    for (int dy = -1; dy <= 1; dy++)
      if (dx || dy) { display.setCursor(x+dx, y+dy); display.print(txt); }
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(x, y); display.print(txt);
}

void drawWeatherIcon(int x, int y, int code) {
  bool sun = (code == 0 || code == 1);
  bool cloud = (code >= 1 && code != -1);
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool storm = code >= 95;
  if (sun) {
    display.fillCircle(x+8, y+8, 5, SSD1306_WHITE);
    for (int a = 0; a < 8; a++) {
      float ang = a * PI / 4;
      display.drawLine(x+8+cos(ang)*8, y+8+sin(ang)*8, x+8+cos(ang)*11, y+8+sin(ang)*11, SSD1306_WHITE);
    }
  }
  if (cloud && !sun) {
    display.fillCircle(x+7, y+12, 5, SSD1306_WHITE);
    display.fillCircle(x+13, y+10, 6, SSD1306_WHITE);
    display.fillRect(x+7, y+12, 10, 5, SSD1306_WHITE);
  }
  if (rain) for (int i = 0; i < 3; i++) display.drawLine(x+5+i*5, y+18, x+3+i*5, y+22, SSD1306_WHITE);
  if (snow) for (int i = 0; i < 3; i++) display.fillCircle(x+5+i*5, y+20, 1, SSD1306_WHITE);
  if (storm) display.drawLine(x+10, y+17, x+7, y+22, SSD1306_WHITE);
}

String weatherText(int code) {
  if (code == 0) return "CLEAR";
  if (code == 1 || code == 2) return "PARTLY CLOUDY";
  if (code == 3) return "CLOUDY";
  if (code == 45 || code == 48) return "FOG";
  if (code >= 51 && code <= 57) return "DRIZZLE";
  if (code >= 61 && code <= 67) return "RAIN";
  if (code >= 71 && code <= 77) return "SNOW";
  if (code >= 80 && code <= 82) return "SHOWERS";
  if (code >= 95) return "STORM";
  return "--";
}
void copyHHMM(const char* iso, char* out) {
  if (iso && strlen(iso) >= 16) { strncpy(out, iso + 11, 5); out[5] = 0; }
  else strcpy(out, "--:--");
}

void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http; http.setConnectTimeout(8000); http.setTimeout(8000);
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += LATITUDE; url += "&longitude="; url += LONGITUDE;
  url += "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m";
  url += "&daily=temperature_2m_max,temperature_2m_min,sunrise,sunset,uv_index_max";
  url += "&temperature_unit=fahrenheit&wind_speed_unit=mph&timezone=auto&forecast_days=3";
  if (!http.begin(client, url)) { Serial.println("http.begin failed"); return; }
  int httpCode = http.GET();
  Serial.printf("Weather HTTP: %d\n", httpCode);
  if (httpCode == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, http.getString())) {
      g_tempF   = doc["current"]["temperature_2m"] | 0.0f;
      g_feelsF  = doc["current"]["apparent_temperature"] | 0.0f;
      g_humidity= doc["current"]["relative_humidity_2m"] | 0;
      g_windMph = doc["current"]["wind_speed_10m"] | 0.0f;
      g_code    = doc["current"]["weather_code"] | -1;
      for (int i = 0; i < 3; i++) {
        g_hiF[i] = doc["daily"]["temperature_2m_max"][i] | 0.0f;
        g_loF[i] = doc["daily"]["temperature_2m_min"][i] | 0.0f;
      }
      copyHHMM(doc["daily"]["sunrise"][0] | "", g_sunrise);
      copyHHMM(doc["daily"]["sunset"][0]  | "", g_sunset);
      g_uv = doc["daily"]["uv_index_max"][0] | 0.0f;
      g_haveWeather = true;
    }
  }
  http.end();
}

// ---------- button actions ----------
void onTap() {
  blinkLed(); lastInteraction = millis();
  if (view == V_CLOCK)      { view = V_MENU; menuIndex = 0; }
  else if (view == V_MENU)  { menuIndex = (menuIndex + 1) % MENU_COUNT; }
  else                      { view = V_MENU; menuIndex = currentPage; }
}
void onHold() {
  blinkLed(); lastInteraction = millis();
  if (view == V_CLOCK) { use24h = !use24h; return; }
  if (view == V_MENU) {
    if (menuIndex == 0) view = V_CLOCK;
    else { currentPage = menuIndex; view = V_PAGE; }
    return;
  }
  if (view == V_PAGE) {
    if (currentPage == 4) {
      unsigned long e = stopwatchElapsed();
      if (swRunning) { swAccumulated += millis() - swStartMillis; swRunning = false; }
      else if (e == 0) { swStartMillis = millis(); swRunning = true; }
      else swAccumulated = 0;
    } else if (currentPage == 5) {
      if (timerRunning) { timerRunning = false; timerRemainingMs = 0; timerPresetIdx = -1; timerLastSetMs = 0; }
      else {
        timerPresetIdx = (timerPresetIdx + 1) % NUM_TIMER_PRESETS;
        timerRemainingMs = (long)timerPresets[timerPresetIdx] * 1000L;
        timerLastSetMs = millis();
      }
    } else if (currentPage == 6) {
      if (pomoPhase == 0) {
        pomoPhase = 1; pomoSession = 0;
        pomoTotalMs = (long)POMO_WORK * 60000L; pomoRemainingMs = pomoTotalMs;
        pomoEndMs = millis() + pomoTotalMs;
      } else { pomoPhase = 0; pomoRemainingMs = 0; }
    } else if (currentPage == 9) {
      brightIdx = (brightIdx + 1) % 3; applyBrightness();
    }
  }
}

// ---------- screens ----------
// ---- car sprites ----
void drawMiniCar(int x, int baseY) {          // mini cybertruck wedge, ~20px wide
  display.fillTriangle(x+19, baseY-4, x+9, baseY-10, x, baseY-6, SSD1306_WHITE);
  display.fillTriangle(x+19, baseY-4, x, baseY-6, x, baseY-3, SSD1306_WHITE);
  display.fillTriangle(x+19, baseY-4, x, baseY-3, x+19, baseY-3, SSD1306_WHITE);
  display.fillCircle(x+5,  baseY-1, 2, SSD1306_WHITE);
  display.fillCircle(x+14, baseY-1, 2, SSD1306_WHITE);
  display.drawPixel(x+5,  baseY-1, SSD1306_BLACK);
  display.drawPixel(x+14, baseY-1, SSD1306_BLACK);
}

// CYBERTRUCK: big angular wedge, centered at cx, wheels on baseY
void drawBigCar(int cx, int baseY) {
  int ftX=cx+36, ftY=baseY-7;    // front tip (top of front slope)
  int apX=cx+8,  apY=baseY-24;   // roof apex
  int rtX=cx-36, rtY=baseY-14;   // rear top
  int rbX=cx-36, rbY=baseY-4;    // rear bottom
  int fbX=cx+36, fbY=baseY-4;    // front bottom
  display.fillTriangle(ftX,ftY, apX,apY, rtX,rtY, SSD1306_WHITE);
  display.fillTriangle(ftX,ftY, rtX,rtY, rbX,rbY, SSD1306_WHITE);
  display.fillTriangle(ftX,ftY, rbX,rbY, fbX,fbY, SSD1306_WHITE);
  // angular window slit (black), following the roofline
  for (int o = 0; o < 3; o++) display.drawLine(cx+6, baseY-20-o, cx-24, baseY-13-o, SSD1306_BLACK);
  // wheels with rims
  int wl = cx-20, wr = cx+20;
  display.fillCircle(wl, baseY-2, 7, SSD1306_WHITE);
  display.fillCircle(wr, baseY-2, 7, SSD1306_WHITE);
  display.fillCircle(wl, baseY-2, 3, SSD1306_BLACK);
  display.fillCircle(wr, baseY-2, 3, SSD1306_BLACK);
  display.drawPixel(wl, baseY-2, SSD1306_WHITE);
  display.drawPixel(wr, baseY-2, SSD1306_WHITE);
  // front light bar
  display.drawLine(cx+35, baseY-7, cx+35, baseY-4, SSD1306_WHITE);
}

// animated wind streaks flowing past (leftward)
void drawWind() {
  const int lanes[5] = {18, 26, 34, 44, 50};
  const int len[5]   = {16, 22, 12, 20, 14};
  const int spd[5]   = {26, 20, 34, 18, 30};   // smaller = faster
  for (int i = 0; i < 5; i++) {
    int phase = (int)((millis() / spd[i]) % 40);
    for (int k = -1; k * 40 < SCREEN_WIDTH + 40; k++) {
      int x = k * 40 - phase;
      display.drawFastHLine(x, lanes[i], len[i], SSD1306_WHITE);
    }
  }
}

void drawWallpaper() {
  display.clearDisplay();
  drawWind();                                                        // wind behind everything
  int baseY = 48, cx = 64;
  display.drawFastHLine(0, baseY + 5, SCREEN_WIDTH, SSD1306_WHITE);  // road
  for (int x = -((int)((millis()/60) % 16)); x < SCREEN_WIDTH; x += 16)
    display.drawFastHLine(x, baseY + 7, 8, SSD1306_WHITE);           // scrolling road dashes
  drawBigCar(cx, baseY);                                             // the truck is the star
  struct tm t; char hm[8] = "--:--";
  if (getLocalTime(&t, 0)) fmtClock(t, hm, sizeof(hm));
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(3, 2); display.print(hm);                        // small time, corner
  if ((millis()/600) % 2 == 0) {
    const char* h = "PRESS TO UNLOCK";
    display.setCursor((SCREEN_WIDTH - (int)strlen(h)*6)/2, 57); display.print(h);
  }
  display.display();
}

void drawClock() {
  display.clearDisplay();
  // ---- same scene as the pomodoro page (the background) ----
  drawWind();
  int baseY = 46, cx = 64;
  display.drawFastHLine(0, baseY + 5, SCREEN_WIDTH, SSD1306_WHITE);
  for (int x = -((int)((millis()/50) % 16)); x < SCREEN_WIDTH; x += 16)
    display.drawFastHLine(x, baseY + 7, 8, SSD1306_WHITE);
  drawBigCar(cx, baseY);
  // ---- clock info layered on top ----
  struct tm t; bool have = getLocalTime(&t, 0);
  char hm[8] = "--:--", ap[4] = "", dateStr[24] = "--";
  if (have) {
    fmtClock(t, hm, sizeof(hm));
    if (!use24h) strftime(ap, sizeof(ap), "%p", &t);
    strftime(dateStr, sizeof(dateStr), "%a %b %d", &t);
  }
  if ((millis() / 500) % 2 == 0) for (int i = 0; hm[i]; i++) if (hm[i] == ':') hm[i] = ' ';
  int tw = strlen(hm) * 12;                 // size-2 digits
  int tx = 3;                               // time on the left
  drawOutlinedText(tx, 6, 2, hm);
  // date + AM/PM stacked just to the right of the time
  drawOutlinedText(tx + tw + 4, 3, 1, dateStr);
  drawOutlinedText(tx + tw + 4, 13, 1, ap);
  drawOutlinedText(3, 56, 1, use24h ? "TAP:MENU HOLD:12H" : "TAP:MENU HOLD:24H");
  display.display();
}

void drawMenu() {
  display.clearDisplay(); drawCorners(); drawHeader("LIBRARY");
  const int VIS = 5;
  int start = menuIndex - VIS / 2;
  if (start < 0) start = 0;
  if (start > MENU_COUNT - VIS) start = MENU_COUNT - VIS;
  for (int r = 0; r < VIS; r++) {
    int idx = start + r, y = 15 + r * 9;
    display.setTextColor(SSD1306_WHITE);
    if (idx == menuIndex) {
      display.drawRect(2, y - 1, SCREEN_WIDTH - 4, 9, SSD1306_WHITE);
      display.fillTriangle(5, y + 1, 5, y + 5, 8, y + 3, SSD1306_WHITE);
    }
    display.setCursor(13, y); display.print(menuNames[idx]);
  }
  if (start > 0) display.fillTriangle(122, 14, 126, 14, 124, 11, SSD1306_WHITE);
  if (start + VIS < MENU_COUNT) display.fillTriangle(122, 59, 126, 59, 124, 62, SSD1306_WHITE);
  display.display();
}

void drawWeather() {
  display.clearDisplay(); drawCorners(); drawHeader("WEATHER");
  display.setTextColor(SSD1306_WHITE);
  if (g_haveWeather) {
    display.setTextSize(2); display.setCursor(4, 16);
    display.print((int)round(g_tempF)); display.print((char)247); display.print("F");
    drawWeatherIcon(96, 14, g_code);
    display.setTextSize(1);
    display.setCursor(4, 36); display.print("FEEL "); display.print((int)round(g_feelsF)); display.print((char)247);
    display.setCursor(64, 36); display.print("HUM "); display.print(g_humidity); display.print("%");
    display.setCursor(4, 45); display.print(weatherText(g_code));
    display.setCursor(4, 55); display.print("WIND "); display.print((int)round(g_windMph)); display.print(" MPH");
  } else {
    display.setTextSize(1); display.setCursor(7, 28); display.print("ACQUIRING...");
  }
  display.display();
}

void drawForecast() {
  display.clearDisplay(); drawCorners(); drawHeader("FORECAST");
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  const char* lbl[3] = {"TODAY", "TMRW", "DAY3"};
  if (g_haveWeather) {
    for (int i = 0; i < 3; i++) {
      int y = 14 + i * 9;
      display.setCursor(4, y); display.print(lbl[i]);
      display.setCursor(52, y); display.print((int)round(g_hiF[i])); display.print("/");
      display.print((int)round(g_loF[i])); display.print((char)247);
    }
    display.setCursor(4, 42); display.print("SUNRISE "); display.print(g_sunrise);
    display.setCursor(4, 51); display.print("SUNSET  "); display.print(g_sunset);
    display.setCursor(92, 42); display.print("UV"); display.print((int)round(g_uv));
  } else {
    display.setCursor(7, 28); display.print("ACQUIRING...");
  }
  display.display();
}

void drawWorldClock() {
  display.clearDisplay(); drawCorners(); drawHeader("WORLD CLOCK");
  display.setTextColor(SSD1306_WHITE);
  char other[16]; timeInZone(TIMEZONE2, other, sizeof(other));
  display.setTextSize(1); display.setCursor(7, 18); display.print(CITY2);
  display.setTextSize(2); display.setCursor(7, 30); display.print(other);
  drawFooter("TAP:BACK");
  display.display();
}

void drawStopwatch() {
  display.clearDisplay(); drawCorners(); drawHeader("STOPWATCH");
  unsigned long e = stopwatchElapsed();
  unsigned long tenths = (e / 100) % 10, totalS = e / 1000;
  char buf[16]; sprintf(buf, "%02u:%02u.%lu", (unsigned)(totalS/60), (unsigned)(totalS%60), tenths);
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2); display.setCursor(6, 20); display.print(buf);
  display.setTextSize(1); display.setCursor(7, 42);
  if (swRunning) display.print("[ RUNNING ]"); else if (e == 0) display.print("[ READY ]"); else display.print("[ STOPPED ]");
  if (swRunning) drawFooter("HOLD:STOP  TAP:BACK");
  else if (e == 0) drawFooter("HOLD:START TAP:BACK");
  else drawFooter("HOLD:RESET TAP:BACK");
  display.display();
}

void drawTimer() {
  display.clearDisplay(); drawCorners(); drawHeader("TIMER");
  long ms = timerRemainingMs < 0 ? 0 : timerRemainingMs;
  int s = ms / 1000; char buf[16]; sprintf(buf, "%02d:%02d", s/60, s%60);
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2); display.setCursor(6, 18); display.print(buf);
  display.setTextSize(1); display.setCursor(7, 38);
  if (timerRunning) display.print("[ RUNNING ]");
  else if (timerRemainingMs > 0 && timerLastSetMs != 0) {
    int left = 3 - (int)((millis() - timerLastSetMs) / 1000); if (left < 0) left = 0;
    display.print("START IN "); display.print(left);
  } else display.print("[ READY ]");
  if (timerRunning && timerTotalMs > 0) {
    int w = (int)(118L * timerRemainingMs / timerTotalMs);
    display.drawRect(5, 48, 118, 5, SSD1306_WHITE);
    if (w > 0) display.fillRect(5, 48, w, 5, SSD1306_WHITE);
  } else drawFooter(timerRemainingMs > 0 ? "HOLD:+TIME TAP:BACK" : "HOLD:SET   TAP:BACK");
  display.display();
}

void drawPomodoro() {
  display.clearDisplay();
  drawWind();
  int baseY = 46, cx = 64;
  display.drawFastHLine(0, baseY + 5, SCREEN_WIDTH, SSD1306_WHITE);          // road
  for (int x = -((int)((millis()/50) % 16)); x < SCREEN_WIDTH; x += 16)
    display.drawFastHLine(x, baseY + 7, 8, SSD1306_WHITE);
  // progress -> checkered finish line slides in from the right
  float frac = 0.0f;
  if (pomoPhase != 0 && pomoTotalMs > 0) frac = 1.0f - (float)pomoRemainingMs / (float)pomoTotalMs;
  if (frac < 0) frac = 0; if (frac > 1) frac = 1;
  int finishX = 140 - (int)(frac * (140 - 64));
  if (finishX < SCREEN_WIDTH + 6) {
    display.drawFastVLine(finishX - 1, baseY - 24, 30, SSD1306_WHITE);
    for (int yy = baseY - 22; yy <= baseY + 4; yy += 3)
      for (int xx = 0; xx < 6; xx += 3)
        if (((yy/3) + (xx/3)) & 1) display.fillRect(finishX + xx, yy, 3, 3, SSD1306_WHITE);
  }
  drawBigCar(cx, baseY);                                                      // the truck is the star
  // timer as a small background readout
  long ms = pomoRemainingMs < 0 ? 0 : pomoRemainingMs; int sc = ms / 1000;
  char buf[8]; sprintf(buf, "%02d:%02d", sc/60, sc%60);
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(SCREEN_WIDTH - 29, 2); display.print(buf);
  display.setCursor(3, 2);
  if (pomoPhase == 0) display.print("READY");
  else if (pomoPhase == 1) { display.print("WORK L"); display.print(pomoSession); }
  else { display.print("BREAK L"); display.print(pomoSession); }
  display.setCursor(3, 57); display.print(pomoPhase == 0 ? "HOLD:GO  TAP:BACK" : "HOLD:STOP TAP:BACK");
  display.display();
}

void drawCountdown() {
  display.clearDisplay(); drawCorners(); drawHeader("COUNTDOWN");
  display.setTextColor(SSD1306_WHITE);
  struct tm tt = {0}; tt.tm_year = cdYear - 1900; tt.tm_mon = cdMonth - 1; tt.tm_mday = cdDay;
  time_t target = mktime(&tt); time_t now = time(nullptr);
  long days = (long)(difftime(target, now) / 86400.0);
  display.setTextSize(1); display.setCursor(7, 16); display.print(cdLabel);
  if (days < 0) { display.setTextSize(2); display.setCursor(7, 30); display.print("PASSED"); }
  else { display.setTextSize(3); display.setCursor(7, 28); display.print(days);
         display.setTextSize(1); display.setCursor(80, 44); display.print("DAYS"); }
  drawFooter("TAP:BACK");
  display.display();
}

void drawSystem() {
  display.clearDisplay(); drawCorners(); drawHeader("SYSTEM");
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(4, 15); display.print("IP  "); display.print(WiFi.localIP().toString());
  display.setCursor(4, 25); display.print("NET "); display.print(WiFi.SSID().substring(0, 16));
  display.setCursor(4, 35); display.print("SIG "); display.print(WiFi.RSSI()); display.print(" dBm");
  unsigned long s = millis() / 1000;
  char up[16]; sprintf(up, "%luh %02lum %02lus", s/3600, (s%3600)/60, s%60);
  display.setCursor(4, 45); display.print("UP  "); display.print(up);
  drawFooter("TAP:BACK");
  display.display();
}

void drawSettings() {
  display.clearDisplay(); drawCorners(); drawHeader("SETTINGS");
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(4, 18); display.print("TIME FMT : "); display.print(use24h ? "24H" : "12H");
  display.setCursor(4, 30); display.print("BRIGHT   : ");
  const char* bl[3] = {"LOW", "MED", "HIGH"}; display.print(bl[brightIdx]);
  display.setCursor(4, 44); display.print("(fmt: hold on clock)");
  drawFooter("HOLD:BRIGHT TAP:BACK");
  display.display();
}

void drawAlert() {
  display.clearDisplay();
  bool on = (millis() / 350) % 2 == 0;
  if (on) {
    display.drawRect(4, 10, SCREEN_WIDTH-8, 40, SSD1306_WHITE);
    display.drawRect(6, 12, SCREEN_WIDTH-12, 36, SSD1306_WHITE);
    display.setTextColor(SSD1306_WHITE); display.setTextSize(2);
    display.setCursor(16, 24); display.print(alertMsg);
  }
  display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(20, 55); display.print("PRESS TO CLEAR");
  display.display();
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Wire.begin();
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LOW);

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) { Serial.println("OLED not found"); while (true) delay(10); }
  applyBrightness();
  display.clearDisplay(); drawCorners();
  display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(10, 28); display.print("LINKING UPLINK...");
  display.display();

  WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 40) { delay(500); Serial.print("."); tries++; }
  Serial.println(); Serial.print("IP: "); Serial.println(WiFi.localIP());

  configTzTime(TIMEZONE, "pool.ntp.org", "time.nist.gov");
  fetchWeather();
  lastWeatherFetch = millis();
  lastInteraction = millis();
}

void loop() {
  unsigned long wInterval = g_haveWeather ? WEATHER_INTERVAL : 15000UL;
  if (millis() - lastWeatherFetch >= wInterval) { fetchWeather(); lastWeatherFetch = millis(); }

  if (!timerRunning && timerRemainingMs > 0 && timerLastSetMs != 0 && millis() - timerLastSetMs >= 3000) {
    timerRunning = true; timerTotalMs = timerRemainingMs; timerEndMs = millis() + timerRemainingMs; timerLastSetMs = 0;
  }
  if (timerRunning) {
    long rem = (long)(timerEndMs - millis());
    if (rem <= 0) { timerRunning = false; timerRemainingMs = 0; timerPresetIdx = -1; triggerAlert("TIME UP"); }
    else timerRemainingMs = rem;
  }

  if (pomoPhase != 0) {
    long rem = (long)(pomoEndMs - millis());
    if (rem <= 0) {
      if (pomoPhase == 1) {
        pomoSession++;
        bool lng = (pomoSession % POMO_LONG_EVERY == 0);
        int m = lng ? POMO_LONG : POMO_SHORT;
        pomoPhase = 2; pomoTotalMs = (long)m * 60000L; pomoRemainingMs = pomoTotalMs; pomoEndMs = millis() + pomoTotalMs;
        triggerAlert("BREAK");
      } else {
        pomoPhase = 1; pomoTotalMs = (long)POMO_WORK * 60000L; pomoRemainingMs = pomoTotalMs; pomoEndMs = millis() + pomoTotalMs;
        triggerAlert("WORK");
      }
    } else pomoRemainingMs = rem;
  }

  if (alerting && millis() - alertSince >= ALERT_TIMEOUT) alerting = false;

  // idle -> sleep
  if (!asleep && !alerting && millis() - lastInteraction >= SLEEP_TIMEOUT) goToSleep();

  // button
  int reading = digitalRead(BUTTON_PIN);
  if (reading == LOW && lastButtonState == HIGH) {
    pressStart = millis(); longFired = false; lastInteraction = millis();
    if (alerting)          { alerting = false; longFired = true; digitalWrite(LED_PIN, LOW); }
    else if (asleep)       { wakeDisplay(); onWallpaper = true; longFired = true; blinkLed(); }   // wake -> wallpaper
    else if (onWallpaper)  { onWallpaper = false; view = V_CLOCK; longFired = true; blinkLed(); } // unlock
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

  // draw (skip entirely while asleep -- panel is off)
  if (!asleep) {
    if (onWallpaper)          drawWallpaper();
    else if (alerting)        drawAlert();
    else if (view == V_CLOCK) drawClock();
    else if (view == V_MENU)  drawMenu();
    else {
      switch (currentPage) {
        case 1: drawWeather();    break;
        case 2: drawForecast();   break;
        case 3: drawWorldClock(); break;
        case 4: drawStopwatch();  break;
        case 5: drawTimer();      break;
        case 6: drawPomodoro();   break;
        case 7: drawCountdown();  break;
        case 8: drawSystem();     break;
        default: drawSettings();  break;
      }
    }
  }

  delay(20);
}