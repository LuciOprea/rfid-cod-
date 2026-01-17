#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Wire.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "time.h"
#include <Preferences.h>
#include <map>

// ------------------------
// Display configuration
// ------------------------
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// ------------------------
// RFID pins (original)
constexpr uint8_t SS_PIN = 21;
constexpr uint8_t RST_PIN = 22;
MFRC522 rfid(SS_PIN, RST_PIN);

// ------------------------
// WiFi / Cloud
const char* WIFI_SSID = "moto g32_8380";
const char* WIFI_PASSWORD = "12345678";
String SHEET_URL = "https://script.google.com/macros/s/AKfycbz8CFCFQSWJx6M9FPwpmdjwD5TUQtVTW6nrlPLSU73Qb91TbNspAfrH77xsACFaevhS/exec"; // replace with your URL

// ------------------------
// RFID UID mapping
std::map<String, String> uidToName = {
  {"39980207", "Lucian"}
};

// ------------------------
// NTP Time
const char* NTP_SERVER = "pool.ntp.org";
const long GMT_OFFSET_SEC = 2 *3600; // 
const int DAYLIGHT_OFFSET_SEC = 0;

// ------------------------
// State
Preferences prefs;
std::map<String, bool> entryState;

// ------------------------
// Timing
static const unsigned long SCAN_DEBOUNCE_MS = 2500UL;
static const unsigned long COLON_BLINK_MS = 500UL;
static const unsigned long SCAN_ANIM_INTERVAL = 500UL;

unsigned long lastColonToggle = 0;
bool colonVisible = true;

String lastSeenUID = "";
unsigned long lastSeenMillis = 0;

int animation_state = 0;
unsigned long scanAnimLastMillis = 0;

bool prevWiFiConnected = false;
unsigned long lastWiFiRetry = 0;

// ------------------------
// Helpers
void centerText(const String &text, int y, int size = 1) {
  int16_t x1, y1; uint16_t w, h;
  display.setTextSize(size);
  display.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(max(0, (SCREEN_WIDTH - (int)w) / 2), y);
  display.print(text);
}

String urlEncode(const String &str) {
  String encoded = "";
  const char *p = str.c_str();
  while (*p) {
    char c = *p++;
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') encoded += c;
    else { char buf[4]; sprintf(buf, "%%%02X", (uint8_t)c); encoded += buf; }
  }
  return encoded;
}

bool getHourMinute(String &hh, String &mm) {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return false;
  char buf[3]; sprintf(buf, "%02d", timeinfo.tm_hour); hh = String(buf);
  sprintf(buf, "%02d", timeinfo.tm_min); mm = String(buf);
  return true;
}

String getDateString() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return String("--/--/--");
  char buffer[9]; strftime(buffer, sizeof(buffer), "%d/%m/%y", &timeinfo);
  return String(buffer);
}

// ------------------------
// Display helpers
void drawWiFiIcon(bool connected) {
  int x = SCREEN_WIDTH - 18;
  display.fillRect(x, 0, 18, 12, SSD1306_BLACK);
  display.setTextColor(SSD1306_WHITE);
  display.drawPixel(x + 9, 6, SSD1306_WHITE);
  display.drawCircleHelper(x + 9, 6, 2, 0x1, SSD1306_WHITE);
  display.drawCircleHelper(x + 9, 6, 4, 0x1, SSD1306_WHITE);
  display.drawCircleHelper(x + 9, 6, 6, 0x1, SSD1306_WHITE);
  if (!connected) display.drawLine(x + 5, 2, x + 13, 10, SSD1306_WHITE);
}

void drawTimeBlinking(int y, int textSize = 3) {
  if (millis() - lastColonToggle >= COLON_BLINK_MS) {
    colonVisible = !colonVisible;
    lastColonToggle = millis();
  }
  String hh, mm; if (!getHourMinute(hh, mm)) { hh = "00"; mm = "00"; }
  String timeStr = colonVisible ? hh + ":" + mm : hh + " " + mm;
  display.setTextSize(textSize);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(timeStr, 0, 0, &x1, &y1, &w, &h);
  int x = max(0, (SCREEN_WIDTH - (int)w) / 2);
  display.setCursor(x, y);
  display.print(timeStr);
}

// ------------------------
// RFID
bool readRFID(String &uidOut) {
  if (!rfid.PICC_IsNewCardPresent()) return false;
  if (!rfid.PICC_ReadCardSerial()) return false;
  String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    char buf[3]; sprintf(buf, "%02X", rfid.uid.uidByte[i]); uid += buf;
  }
  uid.toUpperCase(); uidOut = uid;
  rfid.PICC_HaltA(); rfid.PCD_StopCrypto1();
  return true;
}

// ------------------------
// Networking & logging
void setupTime() { configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER); }

void connectToWiFi(unsigned long timeoutMs = 10000) {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) delay(200);
}

void logToSheet(const String &name, const String &entry, const String &uid) {
  if (WiFi.status() != WL_CONNECTED) return;
  struct tm timeinfo; if (!getLocalTime(&timeinfo)) return;
  char dateBuf[9], timeBuf[9];
  strftime(dateBuf, sizeof(dateBuf), "%d/%m/%y", &timeinfo);
  strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S", &timeinfo);
  String url = SHEET_URL + "?name=" + urlEncode(name) + "&entry=" + urlEncode(entry) + "&rfid=" + urlEncode(uid) + "&date=" + urlEncode(String(dateBuf)) + "&time=" + urlEncode(String(timeBuf));
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, url)) return;
  int httpCode = http.GET();
  if (httpCode > 0) Serial.println(http.getString());
  http.end();
}

// ------------------------
// Screens
void showDefaultScreen() {
  display.clearDisplay();
  bool connected = WiFi.status() == WL_CONNECTED;
  drawWiFiIcon(connected);
  drawTimeBlinking(12, 3);
  display.display();
}

void showRFIDScreen(const String &status, const String &name) {
  display.clearDisplay();
  display.fillRect(0,0,SCREEN_WIDTH,18,SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK); display.setTextSize(1);
  centerText(status,5,1);
  display.setTextColor(SSD1306_WHITE); display.setTextSize(2);
  centerText(name, 30,2);
  display.display();
}

// ------------------------
// Arduino core
void setup() {
  Serial.begin(115200);
  Wire.begin(4,5);  // Keep original pins for I2C display
  if (!display.begin(SSD1306_SWITCHCAPVCC,0x3C)) Serial.println("Display init failed!");
  else display.clearDisplay();
  SPI.begin(); rfid.PCD_Init();
  lastColonToggle = scanAnimLastMillis = millis();
  WiFi.mode(WIFI_STA); WiFi.setAutoReconnect(true); WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-start<8000) { delay(40); }
  if(WiFi.status()==WL_CONNECTED){ setupTime(); prevWiFiConnected=true; }
}

void loop() {
  showDefaultScreen();
  String uid;
  if(readRFID(uid)){
    Serial.println("RFID UID: "+uid);
    unsigned long now = millis();
    if(uid==lastSeenUID && now-lastSeenMillis<SCAN_DEBOUNCE_MS) return;
    lastSeenUID=uid; lastSeenMillis=now;
    String name = uidToName.count(uid)?uidToName[uid]:"Unknown";
    bool isEntry = !entryState[uid]; entryState[uid]=isEntry;
    String status = isEntry?"ENTRY":"EXIT";
    showRFIDScreen(status,name);
    logToSheet(name,status,uid);
    delay(1200);
  }
  delay(80);
}
