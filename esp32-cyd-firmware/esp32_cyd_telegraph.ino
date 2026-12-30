/*
 * ============================================================================
 * เกมส่งโทรเลขรหัสมอร์ส พิพิธภัณฑ์อัยการไทย • กรมอัยการ
 * ESP32 CYD (ESP32-2432S028R) 2.8" 320x240 + ปุ่มคันเคาะหัวเห็ด EB2F-11M
 *
 * ฟอนต์บนจอ (LittleFS):
 *  - หน้าจอเมนู/คีย์บอร์ด/เคาะรหัส: TH Sarabun New Bold (/ui16.vlw, /ui28.vlw)
 *  - ใบโทรเลขสีกระดาษเก่า ท. 102:  pspimpdeedIISM (/thai14.vlw, /thai24.vlw)
 *  - ลายเซ็นหมึกดำบนใบโทรเลข:     SOV_300 (/sign28.vlw)
 * ============================================================================
 */

#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <Update.h>
#include <TFT_eSPI.h>
#include <qrcode.h>
#include <time.h>
#include <math.h>
#include <soc/rtc_io_reg.h>
#include <soc/soc.h>

#include "config.h"
#include "thai_era_time.h"
#include "morse_table.h"

// ---------------- COLOR PALETTE (RGB565) ----------------
#define COL_BG          0x0841 // #07080a
#define COL_BAR         0x10A3 // #12151c
#define COL_GOLD        0xD566 // #d4af37
#define COL_CARD        0x18C4 // #141821
#define COL_CARD_FOCUS  0x2105 // #1c202b
#define COL_KEY         0x1926 // #1e2430
#define COL_KEY_FN      0x2988 // #2b3242
#define COL_PAPER       0xD5B1 // #d4b588 กระดาษโทรเลขเก่า ท. 102
#define COL_PAPER_EDGE  0x6A85 // ขอบกระดาษเก่า
#define COL_INK         0x18C2 // หมึกดำอมน้ำตาล
#define COL_STAMP       0x88E3 // #8f1d1d ตราประทับสีแดง

#define TOUCH_Z_THRESHOLD 65
#define IDLE_ATTRACT_MS   45000UL  // เข้าโหมด Attract Mode โชว์แอนิเมชันเมื่อว่าง 45 วินาที
#define IDLE_RESET_MS     120000UL // รีเซ็ตกลับหน้าแรกอัตโนมัติเมื่อไม่มีการใช้งาน 2 นาที
#define IDLE_DIM_MS       180000UL // หรี่ไฟจอเหลือ 10% อัตโนมัติเมื่อไม่มีการใช้งาน 3 นาที
#define BL_BRIGHT_FULL    255
#define BL_BRIGHT_DIM     26       // ~10% ของ 255

// ---------------- OBJECTS ----------------
TFT_eSPI tft = TFT_eSPI();
Preferences prefs;
WebServer webServer(80);
String remoteUrl = "";
bool apModeActive = false;

// ค่า Wi-Fi และ QR Base URL ที่บันทึกใน NVS (กรอกเองผ่านหน้าเว็บ /wifi ได้เลย)
String savedWifiSsid = "";
String savedWifiPass = "";
String savedQrBaseUrl = "";
String cachedScanJson = "[]";

// รายชื่อเจ้าหน้าที่รับส่งโทรเลข (เก็บถาวรใน NVS แก้ไข/เพิ่ม/เวียน/ล็อกคนเดียวผ่าน /officers)
String officerNames[12];
int officerCount = 4;
bool officerLockMode = false;
int officerLockIdx = 0;

enum AppScreen { SCREEN_MENU, SCREEN_WIFI, SCREEN_FORM, SCREEN_KEYING, SCREEN_SLIP, SCREEN_QR, SCREEN_ATTRACT };
enum ActiveField { FIELD_SENDER = 0, FIELD_RECEIVER = 1, FIELD_MESSAGE = 2 };
enum LoadedFont {
  FONT_NONE = 0,
  FONT_UI = 1,        // TH Sarabun New Bold 18px
  FONT_UI_TITLE = 2,  // TH Sarabun New Bold 26px (หัวข้อใหญ่หน้าแรก)
  FONT_UI_BIG = 3,    // TH Sarabun New Bold 36px (ตัวอักษรใหญ่หน้าเคาะ)
  FONT_SLIP = 4,      // pspimpdeedIISM 16px (รายละเอียดใบโทรเลข)
  FONT_SLIP_BIG = 5,  // pspimpdeedIISM 28px (ข้อความหลักบนใบโทรเลข)
  FONT_SIGN = 6       // SOV_300 32px (ลายเซ็นหมึกดำ)
};

AppScreen currentScreen = SCREEN_MENU;
ActiveField activeField = FIELD_SENDER;
LoadedFont currentFont = FONT_NONE;
int kbPage = 0;

bool fsReady = false;
bool hasUi16 = false, hasUi22 = false, hasUi28 = false;
bool hasThai14 = false, hasThai24 = false, hasSign28 = false;
bool wifiConnected = false;
bool ntpSynced = false;

// ค่าคาลิเบรตทัชสกรีน (เก็บถาวรใน NVS — รองรับทั้งแกนสลับ/กลับด้านอัตโนมัติ)
struct TouchCal {
  bool valid;
  bool swapXY;
  int32_t rawX1; // ค่า raw ณ พิกัดจอ x=24
  int32_t rawX2; // ค่า raw ณ พิกัดจอ x=296
  int32_t rawY1; // ค่า raw ณ พิกัดจอ y=24
  int32_t rawY2; // ค่า raw ณ พิกัดจอ y=216
};
TouchCal tcal = { false, false, 300, 3800, 300, 3800 };

// ข้อมูลผู้ส่ง - ผู้รับ - ข้อความ (เริ่มต้นว่างเปล่า ให้ผู้เยี่ยมชมกรอกเอง)
String fields[3] = { "", "", "" };
String currentLang = "th";

// ข้อความแนะนำ 5 คำ (ขนาดพอดีจอ 320px แตะเลือกได้ทันที)
static const char* SUGGESTIONS[] = {
  "สวัสดีปีใหม่", "คิดถึง", "สวัสดี", "โชคดี", "รักนะ"
};
constexpr int SUGGEST_COUNT = sizeof(SUGGESTIONS) / sizeof(SUGGESTIONS[0]);
static const int SUGGEST_W[SUGGEST_COUNT] = { 74, 46, 50, 48, 44 };

struct SymbolStep {
  String glyph;
  String code;
};
SymbolStep steps[MAX_FIELD_CHARS];
int stepCount = 0;
int curStepIdx = 0;
int curSymIdx = 0;
uint32_t replayCounter = 0;
String currentMorseRaw = "";

struct SlipRecord {
  int seqNum;
  int rsYear;
  time_t epoch;
  String serialAscii;
  String serialThai;
  String sender;
  String receiver;
  String message;
  String officerName;
  String dateStr;
  String fullTime;
  String qrUrl;
  String lang;
};
SlipRecord lastSlip;

bool keyPressed = false;
unsigned long lastDebounceTime = 0;
unsigned long keyPressStart = 0;
int lastRawReading = HIGH;
unsigned long lastTouchMs = 0;
bool wasTouching = false;
bool touchKeyHolding = false;
unsigned long touchKeyStartMs = 0;

// สถานะจับเวลาพักหน้าจอ (Auto-Reset Idle + Auto-Dim Backlight)
unsigned long lastActivityMs = 0;
bool idleResetDone = false;
bool isScreenDimmed = false;

void setBacklightBrightness(uint8_t duty) {
  ledcWrite(TFT_BL_PIN, duty);
}

void recordActivity() {
  lastActivityMs = millis();
  idleResetDone = false;
  if (isScreenDimmed) {
    isScreenDimmed = false;
    setBacklightBrightness(BL_BRIGHT_FULL);
  }
}

// ============================================================================
// SMOOTH THAI FONT SWITCHER (LittleFS)
// ============================================================================
void selectFont(LoadedFont f) {
  if (currentFont == f) return;
  if (f == FONT_UI && hasUi16) {
    tft.loadFont("ui16", LittleFS); currentFont = FONT_UI;
  } else if (f == FONT_UI_TITLE && hasUi22) {
    tft.loadFont("ui22", LittleFS); currentFont = FONT_UI_TITLE;
  } else if (f == FONT_UI_BIG && hasUi28) {
    tft.loadFont("ui28", LittleFS); currentFont = FONT_UI_BIG;
  } else if (f == FONT_SLIP && hasThai14) {
    tft.loadFont("thai14", LittleFS); currentFont = FONT_SLIP;
  } else if (f == FONT_SLIP_BIG && hasThai24) {
    tft.loadFont("thai24", LittleFS); currentFont = FONT_SLIP_BIG;
  } else if (f == FONT_SIGN && hasSign28) {
    tft.loadFont("sign28", LittleFS); currentFont = FONT_SIGN;
  } else if (hasUi16) {
    tft.loadFont("ui16", LittleFS); currentFont = FONT_UI;
  } else {
    if (currentFont != FONT_NONE) tft.unloadFont();
    currentFont = FONT_NONE;
  }
}

// ============================================================================
// EXACT 12-BIT XPT2046 TOUCH DRIVER + 3-POINT CALIBRATION (NVS)
// ============================================================================
static inline uint16_t xptRead12(uint8_t cmd) {
  SPI.transfer(cmd);
  uint16_t hi = SPI.transfer(0x00);
  uint16_t lo = SPI.transfer(0x00);
  return ((hi << 8) | lo) >> 3;
}

static int16_t median5(int16_t a[5]) {
  for (int i = 0; i < 4; i++) {
    for (int j = i + 1; j < 5; j++) {
      if (a[j] < a[i]) { int16_t t = a[i]; a[i] = a[j]; a[j] = t; }
    }
  }
  return a[2];
}

bool readRawTouch(int16_t& rx, int16_t& ry, int16_t& rz) {
  // 1. ตรวจขา PENIRQ (GPIO 36) ก่อนดึง CS ลง — เมื่อไม่แตะจอจะเป็น HIGH เสมอ (กันทัชผี 100%)
  //    และเมื่อแตะไม่ว่าจะฝั่งซ้ายหรือขวา ฮาร์ดแวร์ XPT2046 จะดึงเป็น LOW ทันทีแม้แตะเบาๆ
  if (digitalRead(XPT2046_IRQ) != LOW) return false;

  SPI.beginTransaction(SPISettings(1500000, MSBFIRST, SPI_MODE0));
  digitalWrite(XPT2046_CS, LOW);

  int16_t z1 = xptRead12(0xB1);
  int16_t z2 = xptRead12(0xC1);
  int16_t z = z1 + 4095 - z2;

  // ทิ้งค่าอ่านครั้งแรก แล้วอ่าน 5 ครั้งหาค่ากลาง
  xptRead12(0x91);
  int16_t xs[5], ys[5];
  for (int i = 0; i < 5; i++) {
    xs[i] = xptRead12(0x91);
    ys[i] = xptRead12(0xD1);
  }

  // ส่ง 0xD0 เพื่อปิด ADC และเปิดใช้งาน PENIRQ กลับมาเหมือนเดิม
  xptRead12(0xD0);
  digitalWrite(XPT2046_CS, HIGH);
  SPI.endTransaction();

  // รอ 60us แล้วเช็ก PENIRQ ซ้ำเพื่อยืนยันว่ายังแตะอยู่จริง (กันสัญญาณรบกวนชั่วขณะ)
  delayMicroseconds(60);
  if (digitalRead(XPT2046_IRQ) != LOW) return false;

  int16_t mx = median5(xs);
  int16_t my = median5(ys);
  if (mx <= 30 || mx >= 4065 || my <= 30 || my >= 4065) return false;

  rx = mx;
  ry = my;
  rz = z;
  return true;
}

bool readTouchXY(int& tx, int& ty) {
  int16_t rx, ry, rz;
  if (!readRawTouch(rx, ry, rz)) return false;

  int32_t sx = tcal.swapXY ? ry : rx;
  int32_t sy = tcal.swapXY ? rx : ry;

  tx = map(sx, tcal.rawX1, tcal.rawX2, 50, 270);
  ty = map(sy, tcal.rawY1, tcal.rawY2, 50, 190);
  tx = constrain(tx, 0, 319);
  ty = constrain(ty, 0, 239);
  return true;
}

void loadTouchCal() {
  prefs.begin("oag_tcal", true);
  tcal.valid = prefs.getBool("v2", false);
  if (tcal.valid) {
    tcal.swapXY = prefs.getBool("sw", false);
    tcal.rawX1 = prefs.getInt("x1", 300);
    tcal.rawX2 = prefs.getInt("x2", 3800);
    tcal.rawY1 = prefs.getInt("y1", 300);
    tcal.rawY2 = prefs.getInt("y2", 3800);
  }
  prefs.end();
}

void saveTouchCal() {
  prefs.begin("oag_tcal", false);
  prefs.putBool("v2", true);
  prefs.putBool("sw", tcal.swapXY);
  prefs.putInt("x1", tcal.rawX1);
  prefs.putInt("x2", tcal.rawX2);
  prefs.putInt("y1", tcal.rawY1);
  prefs.putInt("y2", tcal.rawY2);
  prefs.end();
}

void waitTapCorner(int cx, int cy, const char* stepTxt, int16_t& outX, int16_t& outY) {
  tft.fillScreen(COL_BG);
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("ตั้งค่าทัชสกรีนให้ตรงนิ้ว", 160, 96);
  tft.setTextColor(TFT_WHITE, COL_BG);
  tft.drawString(stepTxt, 160, 126);

  // วาดเป้ากากบาทสีทอง + แดง
  tft.drawCircle(cx, cy, 12, COL_GOLD);
  tft.drawFastHLine(cx - 16, cy, 33, TFT_RED);
  tft.drawFastVLine(cx, cy - 16, 33, TFT_RED);

  // รอให้ปล่อยนิ้วก่อน
  int16_t rx, ry, rz;
  while (readRawTouch(rx, ry, rz)) delay(20);
  delay(150);

  // รอการแตะที่นิ่ง
  while (true) {
    if (readRawTouch(rx, ry, rz)) {
      delay(40);
      int32_t sumX = 0, sumY = 0;
      int cnt = 0;
      for (int i = 0; i < 6; i++) {
        if (readRawTouch(rx, ry, rz)) { sumX += rx; sumY += ry; cnt++; }
        delay(15);
      }
      if (cnt >= 4) {
        outX = sumX / cnt;
        outY = sumY / cnt;
        tft.fillCircle(cx, cy, 8, TFT_GREEN);
        while (readRawTouch(rx, ry, rz)) delay(20);
        delay(200);
        return;
      }
    }
    delay(15);
  }
}

void runTouchCalibration() {
  int16_t x1, y1, x2, y2, x3, y3;
  waitTapCorner(50, 50,   "1/3 แตะเครื่องหมาย + ซ้ายบน", x1, y1);
  waitTapCorner(270, 50,  "2/3 แตะเครื่องหมาย + ขวาบน", x2, y2);
  waitTapCorner(50, 190,  "3/3 แตะเครื่องหมาย + ซ้ายล่าง", x3, y3);

  // ตรวจอัตโนมัติว่าแกน X/Y สลับกันหรือไม่
  int32_t dx = abs(x2 - x1);
  int32_t dy = abs(y2 - y1);
  tcal.swapXY = (dy > dx);
  if (!tcal.swapXY) {
    tcal.rawX1 = x1; tcal.rawX2 = x2;
    tcal.rawY1 = y1; tcal.rawY2 = y3;
  } else {
    tcal.rawX1 = y1; tcal.rawX2 = y2;
    tcal.rawY1 = x1; tcal.rawY2 = x3;
  }
  tcal.valid = true;
  saveTouchCal();
  Serial.printf("[CAL] Saved swapXY=%d x1=%d x2=%d y1=%d y2=%d\n",
                tcal.swapXY, tcal.rawX1, tcal.rawX2, tcal.rawY1, tcal.rawY2);
}

// ============================================================================
// UTF-8 & URL ENCODING HELPERS
// ============================================================================
int countUtf8Chars(const String& s) {
  int count = 0;
  for (size_t i = 0; i < s.length(); i++) {
    if (((unsigned char)s[i] & 0xC0) != 0x80) count++;
  }
  return count;
}

void popUtf8Char(String& s) {
  if (s.length() == 0) return;
  int i = s.length() - 1;
  while (i > 0 && (((unsigned char)s[i] & 0xC0) == 0x80)) {
    i--;
  }
  s.remove(i);
}

String urlEncodeUTF8(const String& str) {
  static const char* HEX_CHARS = "0123456789ABCDEF";
  String out = "";
  out.reserve(str.length() * 2);
  for (size_t i = 0; i < str.length(); i++) {
    unsigned char c = (unsigned char)str[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += HEX_CHARS[(c >> 4) & 0x0F];
      out += HEX_CHARS[c & 0x0F];
    }
  }
  return out;
}

String csvEscape(const String& s) {
  String out = s;
  out.replace("\"", "\"\"");
  return "\"" + out + "\"";
}

// ============================================================================
// TIME (NTP / FALLBACK), NVS COUNTER & BACKUP LOGGING
// ============================================================================
void getDateTimeNow(int& y, int& mo, int& d, int& h, int& mi, time_t& epochOut) {
  struct tm timeinfo;
  if (getLocalTime(&timeinfo, 20)) {
    y = timeinfo.tm_year + 1900;
    mo = timeinfo.tm_mon + 1;
    d = timeinfo.tm_mday;
    h = timeinfo.tm_hour;
    mi = timeinfo.tm_min;
    epochOut = mktime(&timeinfo);
    ntpSynced = true;
    return;
  }
  y = 2026; mo = 11; d = 29;
  unsigned long mins = millis() / 60000UL;
  h = (9 + (mins / 60)) % 24;
  mi = mins % 60;
  epochOut = 0;
}

int nextSlipSerialNVS(int rsYear) {
  prefs.begin("oag_tlg", false);
  int savedYear = prefs.getInt("rs_year", 0);
  int seq = prefs.getInt("seq", 0);
  if (savedYear != rsYear) {
    seq = 1;
    prefs.putInt("rs_year", rsYear);
  } else {
    seq++;
  }
  prefs.putInt("seq", seq);
  prefs.end();
  return seq;
}

int getCurrentSlipSeqNVS() {
  prefs.begin("oag_tlg", true);
  int seq = prefs.getInt("seq", 0);
  prefs.end();
  return seq;
}

void resetSlipSeqNVS() {
  prefs.begin("oag_tlg", false);
  prefs.putInt("seq", 0);
  prefs.end();
}

void saveBackupLog(const SlipRecord& rec) {
  if (fsReady) {
    bool isNew = !LittleFS.exists("/telegraph_log.csv");
    File f = LittleFS.open("/telegraph_log.csv", FILE_APPEND);
    if (f) {
      if (isNew) {
        const uint8_t bom[3] = { 0xEF, 0xBB, 0xBF };
        f.write(bom, 3);
        f.println("epoch,serial,date_rs,thai_time,sender,receiver,message,officer,qr_url");
      }
      f.print((unsigned long)rec.epoch); f.print(",");
      f.print(csvEscape(rec.serialThai)); f.print(",");
      f.print(csvEscape(rec.dateStr)); f.print(",");
      f.print(csvEscape(rec.fullTime)); f.print(",");
      f.print(csvEscape(rec.sender)); f.print(",");
      f.print(csvEscape(rec.receiver)); f.print(",");
      f.print(csvEscape(rec.message)); f.print(",");
      f.print(csvEscape(rec.officerName)); f.print(",");
      f.println(csvEscape(rec.qrUrl));
      f.close();
    }
  }

  String webhook = String(BACKUP_WEBHOOK_URL);
  if (wifiConnected && webhook.length() > 8) {
    HTTPClient http;
    http.setTimeout(3000);
    if (http.begin(webhook)) {
      http.addHeader("Content-Type", "application/json");
      String payload = "{\"epoch\":" + String((unsigned long)rec.epoch) +
                       ",\"serial\":\"" + rec.serialAscii + "\"" +
                       ",\"sender\":\"" + rec.sender + "\"" +
                       ",\"receiver\":\"" + rec.receiver + "\"" +
                       ",\"message\":\"" + rec.message + "\"}";
      int code = http.POST(payload);
      Serial.printf("[BACKUP] Webhook HTTP %d\n", code);
      http.end();
    }
  }
}

// Match HTML maxlength, counting supplementary characters as two UTF-16 units.
String limitField(const String& text, int remaining) {
  for (size_t i = 0; i < text.length(); ++i) {
    uint8_t c = text[i];
    if ((c & 0xc0) == 0x80) continue;
    remaining -= c >= 0xf0 ? 2 : 1;
    if (remaining < 0) return text.substring(0, i);
  }
  return text;
}

String readGameField(const char* name) {
  String text = webServer.arg(name);
  text.trim();
  return limitField(text, MAX_FIELD_CHARS);
}

void parseOfficerList(const String& raw) {
  officerCount = 0;
  int start = 0;
  while (start < (int)raw.length() && officerCount < 12) {
    int sep = raw.indexOf('|', start);
    String item = (sep < 0) ? raw.substring(start) : raw.substring(start, sep);
    item.trim();
    if (item.length() > 0) officerNames[officerCount++] = limitField(item, MAX_OFFICER_CHARS);
    if (sep < 0) break;
    start = sep + 1;
  }
  if (officerCount == 0) {
    officerNames[0] = "ดอม";
    officerNames[1] = "นิช";
    officerNames[2] = "ป่าน";
    officerNames[3] = "ติ๊ก";
    officerCount = 4;
  }
  if (officerLockIdx < 0 || officerLockIdx >= officerCount) officerLockIdx = 0;
}

void loadOfficerConfig() {
  prefs.begin("oag_off", true);
  String raw = prefs.getString("list", "ดอม|นิช|ป่าน|ติ๊ก");
  officerLockMode = prefs.getBool("lock", false);
  officerLockIdx = prefs.getInt("lidx", 0);
  prefs.end();
  parseOfficerList(raw);
}

void saveOfficerConfig(const String& raw, bool lockMode, int lockIdx) {
  parseOfficerList(raw);
  officerLockMode = lockMode;
  officerLockIdx = constrain(lockIdx, 0, officerCount - 1);
  String clean = "";
  for (int i = 0; i < officerCount; i++) {
    if (i > 0) clean += "|";
    clean += officerNames[i];
  }
  prefs.begin("oag_off", false);
  prefs.putString("list", clean);
  prefs.putBool("lock", officerLockMode);
  prefs.putInt("lidx", officerLockIdx);
  prefs.end();
}

String getActiveOfficerName(int seqNum) {
  if (officerCount <= 0) return "ดอม";
  if (officerLockMode) return officerNames[constrain(officerLockIdx, 0, officerCount - 1)];
  int idx = (seqNum > 0 ? (seqNum - 1) : 0) % officerCount;
  return officerNames[idx];
}

void loadWiFiConfig() {
  prefs.begin("oag_wifi", true);
  savedWifiSsid = prefs.getString("ssid", "");
  savedWifiPass = prefs.getString("pass", "");
  savedQrBaseUrl = prefs.getString("qr", "");
  prefs.end();

  if (savedWifiSsid.length() == 0 && String(WIFI_SSID) != "YOUR_MUSEUM_WIFI") {
    savedWifiSsid = String(WIFI_SSID);
    savedWifiPass = String(WIFI_PASSWORD);
  }
  if (savedQrBaseUrl.length() < 8 || savedQrBaseUrl.indexOf("YOUR_GITHUB_USER") >= 0) {
    savedQrBaseUrl = String(QR_BASE_URL);
  }
}

void saveWiFiConfig(const String& ssid, const String& pass, const String& qrBase) {
  prefs.begin("oag_wifi", false);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  if (qrBase.length() > 0) prefs.putString("qr", qrBase);
  prefs.end();
}

void scanWiFiIntoCache() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  int n = WiFi.scanNetworks(false, false);
  String json = "[";
  int added = 0;
  for (int i = 0; i < n && added < 15; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    // กันชื่อซ้ำ
    if (json.indexOf("\"" + s + "\"") >= 0) continue;
    s.replace("\"", "\\\"");
    if (added > 0) json += ",";
    json += "{\"ssid\":\"" + s + "\",\"rssi\":" + String(WiFi.RSSI(i)) + "}";
    added++;
  }
  json += "]";
  WiFi.scanDelete();
  cachedScanJson = json;
  Serial.printf("[WIFI] Pre-scan found %d networks\n", added);
}

void startFallbackAP() {
  scanWiFiIntoCache(); // สแกนเก็บรายชื่อ Wi-Fi 2.4GHz ไว้ก่อนเปิด AP (กัน AP หลุดตอนกดสแกน)
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  if (strlen(AP_PASSWORD) >= 8) WiFi.softAP(AP_SSID, AP_PASSWORD, 1, 0, 4);
  else WiFi.softAP(AP_SSID, nullptr, 1, 0, 4);
  apModeActive = true;
  remoteUrl = "http://" + WiFi.softAPIP().toString();
  Serial.printf("[AP] Started Wi-Fi '%s' -> %s\n", AP_SSID, remoteUrl.c_str());
}

void connectWiFiAndNTP() {
  loadWiFiConfig();

  tft.fillScreen(COL_BG);
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("พิพิธภัณฑ์อัยการไทย - กรมอัยการ", 160, 92);
  tft.setTextColor(TFT_LIGHTGREY, COL_BG);
  tft.drawString(savedWifiSsid.length() ? ("กำลังเชื่อมต่อ " + savedWifiSsid) : "กำลังเปิดโหมดตั้งค่า Wi-Fi...", 160, 122);

  if (savedWifiSsid.length() == 0) {
    wifiConnected = false;
    startFallbackAP();
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(savedWifiSsid.c_str(), savedWifiPass.c_str());

  unsigned long t0 = millis();
  int dotX = 110;
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < WIFI_CONNECT_TIMEOUT_MS) {
    delay(250);
    tft.fillCircle(dotX, 150, 3, COL_GOLD);
    dotX += 10;
    if (dotX > 210) dotX = 110;
  }

  wifiConnected = (WiFi.status() == WL_CONNECTED);
  if (wifiConnected) {
    apModeActive = false;
    remoteUrl = "http://" + WiFi.localIP().toString();
    Serial.printf("[WIFI] Connected! Web Remote: %s\n", remoteUrl.c_str());
    configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER_1, NTP_SERVER_2);
    struct tm ti;
    if (getLocalTime(&ti, 2500)) ntpSynced = true;
  } else {
    startFallbackAP();
  }
}

// ============================================================================
// CW RADIO TELEGRAPH DAC AUDIO SYNTHESIZER (GPIO 26 DAC2 -> SC8002B Amp)
// - คลื่นไซน์บริสุทธิ์ 700Hz (CW Radio Telegraph แท้ ไม่แตกพร่าเหมือน Square wave)
// - Soft Attack/Release 5ms (Key-click filter ไม่มีเสียงป๊อกตอนกด/ปล่อย)
// - ปรับความดังได้ 0-100% บันทึกถาวรใน NVS
// ============================================================================
static constexpr uint32_t AUDIO_TICK_US = 62;       // ~16,129 Hz sample rate
static constexpr uint32_t AUDIO_SR_HZ   = 16129;
static int8_t  SINE_LUT[256];
static hw_timer_t* audioTimer = nullptr;

static volatile uint16_t audioPhase = 0;
static volatile uint16_t audioPhaseStep = (uint16_t)((TONE_FREQ_HZ * 65536UL) / AUDIO_SR_HZ);
static volatile uint16_t audioEnv = 0;       // 0..256 (soft 5ms envelope)
static volatile bool     audioGate = false;
static volatile uint8_t  audioVolScale = 0;  // 0..127 (perceptual curve)
static volatile uint32_t audioAutoStopSamples = 0;
int speakerVolume = DEFAULT_SPEAKER_VOL;     // 0..100%
bool attractSoundEnabled = true;             // เปิด/ปิดเสียงติ๊ดๆ ตอนแอนิเมชันพักจอ (จำถาวรใน NVS)

static void IRAM_ATTR onAudioTimer() {
  if (audioAutoStopSamples > 0) {
    audioAutoStopSamples--;
    if (audioAutoStopSamples == 0) {
      audioGate = false;
    }
  }
  if (audioGate) {
    if (audioEnv < 256) {
      uint16_t next = audioEnv + 2;
      audioEnv = (next > 256) ? 256 : next;
    }
  } else if (audioEnv > 0) {
    audioEnv = (audioEnv > 2) ? (audioEnv - 2) : 0;
  }

  uint32_t dacVal = 128;
  if (audioEnv > 0 && audioVolScale > 0) {
    audioPhase += audioPhaseStep;
    int32_t s = SINE_LUT[audioPhase >> 8];
    int32_t amp = (s * (int32_t)audioEnv * (int32_t)audioVolScale) >> 15;
    dacVal = (uint32_t)(128 + amp);
  }
  SET_PERI_REG_BITS(RTC_IO_PAD_DAC2_REG, RTC_IO_PDAC2_DAC, dacVal, RTC_IO_PDAC2_DAC_S);
}

void applySpeakerVolume(int vol, bool saveNvs) {
  vol = constrain(vol, 0, 100);
  speakerVolume = vol;
  if (vol == 0) {
    audioVolScale = 0;
  } else {
    // เส้นโค้งกำลัง 1.25 เต็มช่วง DAC 127 เพื่อให้ได้ความดังที่ชัดเจนและปรับละเอียดได้ตลอด 0-100%
    float norm = (float)vol / 100.0f;
    int scaled = (int)roundf(powf(norm, 1.25f) * 127.0f);
    if (scaled < 4) scaled = 4;
    audioVolScale = (uint8_t)constrain(scaled, 4, 127);
  }
  if (saveNvs) {
    prefs.begin("oag_cfg", false);
    prefs.putInt("vol", speakerVolume);
    prefs.end();
  }
}

void initSpeakerDAC() {
  // คลื่นไซน์บริสุทธิ์ 100% (Pure Sine 700Hz + Soft Envelope ~8ms) นุ่ม ใส สบายหู
  // โดยยังคงช่วงความดัง DAC เต็มสเกล 127 ให้เร่งความดังจากรีโมทได้เต็มที่
  for (int i = 0; i < 256; i++) {
    SINE_LUT[i] = (int8_t)roundf(sinf((float)i * 2.0f * (float)M_PI / 256.0f) * 127.0f);
  }
  prefs.begin("oag_cfg", true);
  int savedVol = prefs.getInt("vol", DEFAULT_SPEAKER_VOL);
  attractSoundEnabled = prefs.getBool("at_snd", true);
  prefs.end();
  applySpeakerVolume(savedVol, false);

  // เปิดวงจร DAC2 บน GPIO 26 ที่ระดับกึ่งกลาง 128 (กันเสียงป๊อก)
  dacWrite(PIN_SPEAKER, 128);
  audioTimer = timerBegin(1000000);
  timerAttachInterrupt(audioTimer, &onAudioTimer);
  timerAlarm(audioTimer, AUDIO_TICK_US, true, 0);
}

void setAttractSound(bool on, bool saveNvs) {
  attractSoundEnabled = on;
  if (!on && currentScreen == SCREEN_ATTRACT) {
    stopMorseTone();
  }
  if (saveNvs) {
    prefs.begin("oag_cfg", false);
    prefs.putBool("at_snd", attractSoundEnabled);
    prefs.end();
  }
}

void startMorseTone() {
  audioAutoStopSamples = 0;
  audioPhaseStep = (uint16_t)((TONE_FREQ_HZ * 65536UL) / AUDIO_SR_HZ);
  audioGate = true;
}

void stopMorseTone() {
  audioAutoStopSamples = 0;
  audioGate = false;
}

void playTimedTone(uint16_t freqHz, uint16_t durationMs) {
  audioPhaseStep = (uint16_t)(((uint32_t)freqHz * 65536UL) / AUDIO_SR_HZ);
  audioAutoStopSamples = ((uint32_t)durationMs * AUDIO_SR_HZ) / 1000UL;
  audioGate = true;
}

void playErrorTone() {
  playTimedTone(190, 140);
}

void playTestBeep() {
  playTimedTone(TONE_FREQ_HZ, MORSE_UNIT_MS);
}

void delayWithWeb(unsigned long ms) {
  unsigned long t0 = millis();
  while (millis() - t0 < ms) {
    webServer.handleClient();
    delay(2);
  }
}

// ทวนเสียงรหัสมอร์สตามมาตรฐานสากล ITU 1:3:1:3 (จุด=1, ขีด=3, เว้นในตัว=1, เว้นระหว่างตัว=3)
void replayAllMorse() {
  delayWithWeb(220);
  for (int i = 0; i < stepCount; i++) {
    String code = steps[i].code;
    for (size_t j = 0; j < code.length(); j++) {
      startMorseTone();
      delayWithWeb(code[j] == '.' ? MORSE_UNIT_MS : (MORSE_UNIT_MS * 3));
      stopMorseTone();
      delayWithWeb(MORSE_UNIT_MS);
    }
    // เว้นเพิ่มอีก 2 หน่วย รวมกับ 1 หน่วยหลังสัญลักษณ์สุดท้าย = 3 หน่วยระหว่างตัวอักษร
    delayWithWeb(MORSE_UNIT_MS * 2);
  }
}

// ============================================================================
// MORSE ENCODER (UTF-8 THAI + ENGLISH)
// ============================================================================
void buildSequence(const String& msg) {
  stepCount = 0;
  currentMorseRaw = "";
  size_t i = 0;
  while (i < msg.length() && stepCount < MAX_FIELD_CHARS) {
    unsigned char c = (unsigned char)msg[i];
    size_t len = 1;
    if ((c & 0xE0) == 0xC0) len = 2;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xF8) == 0xF0) len = 4;

    String ch = msg.substring(i, i + len);
    i += len;

    const char* code = lookupMorse(ch);
    if (code != nullptr) {
      steps[stepCount].glyph = ch;
      steps[stepCount].code = String(code);
      if (currentMorseRaw.length() > 0) currentMorseRaw += " ";
      currentMorseRaw += code;
      stepCount++;
    }
  }
  curStepIdx = 0;
  curSymIdx = 0;
}

// ============================================================================
// UI RENDERING (เมนูใช้ TH Sarabun New Bold / ใบโทรเลขใช้ pspimpdeedIISM + SOV_300)
// ============================================================================
// Only shorten the TFT preview. Keep the complete values in logs and QR.
String fitPreview(String text, int width) {
  if (tft.textWidth(text) <= width) return text;
  int available = width - tft.textWidth("...");
  while (text.length() && tft.textWidth(text) > available) {
    size_t i = text.length() - 1;
    while (i && (text[i] & 0xc0) == 0x80) --i;
    text.remove(i);
  }
  return text + "...";
}

void drawTopBar() {
  int y, mo, d, h, mi;
  time_t ep;
  getDateTimeNow(y, mo, d, h, mi, ep);
  ThaiEraTime era = formatThaiEraTime(y, mo, d, h, mi);

  tft.fillRect(0, 0, 320, 21, COL_BAR);
  tft.drawFastHLine(0, 21, 320, COL_GOLD);
  tft.fillCircle(8, 10, 3, wifiConnected ? TFT_GREEN : TFT_RED);

  selectFont(FONT_UI);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(COL_GOLD, COL_BAR);
  tft.drawString("พิพิธภัณฑ์อัยการไทย - กรมอัยการ", 15, 11);

  char tBuf[16];
  snprintf(tBuf, sizeof(tBuf), "%02d:%02d", h, mi);
  String rightTxt = toThaiNum(era.rsText) + " " + toThaiNum(String(tBuf));
  tft.setTextDatum(MR_DATUM);
  tft.drawString(rightTxt, 315, 11);
}

// ฟังก์ชันช่วยวาด QR Code ลงบนจอ (ใช้ได้ทั้งหน้าแรกสำหรับพิมพ์ผ่านเว็บ และหน้าโหลดใบโทรเลข)
void drawQrBoxAt(const String& url, int boxX, int boxY, int maxBoxPx) {
  uint8_t ver = 3;
  int len = url.length();
  if (len > 42) ver = 5;
  if (len > 84) ver = 7;
  if (len > 122) ver = 9;
  if (len > 170) ver = 11;
  if (len > 213) ver = 12;

  QRCode qrcode;
  uint8_t* qrData = (uint8_t*)malloc(qrcode_getBufferSize(ver));
  if (!qrData) return;

  qrcode_initText(&qrcode, qrData, ver, ECC_LOW, url.c_str());

  int pad = 5;
  int avail = maxBoxPx - pad * 2;
  int scale = max(2, avail / qrcode.size);
  int qrPx = qrcode.size * scale;
  int boxW = qrPx + pad * 2;
  int startX = boxX + (maxBoxPx - boxW) / 2;
  int startY = boxY + (maxBoxPx - boxW) / 2;

  tft.fillRoundRect(startX, startY, boxW, boxW, 6, TFT_WHITE);
  for (uint8_t y = 0; y < qrcode.size; y++) {
    for (uint8_t x = 0; x < qrcode.size; x++) {
      if (qrcode_getModule(&qrcode, x, y)) {
        tft.fillRect(startX + pad + x * scale, startY + pad + y * scale, scale, scale, TFT_BLACK);
      }
    }
  }
  free(qrData);
}

// หน้าเมนูหลัก: เลือก "เข้าเกมส่งโทรเลข" หรือ "ตั้งค่าเชื่อมต่อ Wi-Fi"
// (วางปุ่มเยื้องขวากลาง x=64..308 เพื่อให้กดติดง่ายแม้ขอบซ้ายจอจะเสื่อม)
void drawMenuScreen() {
  tft.fillScreen(COL_BG);
  drawTopBar();

  int y, mo, d, h, mi;
  time_t ep;
  getDateTimeNow(y, mo, d, h, mi, ep);
  ThaiEraTime era = formatThaiEraTime(y, mo, d, h, mi);

  // กล่องหัวข้อ + สถานะ Wi-Fi ปัจจุบัน
  tft.fillRoundRect(10, 28, 300, 72, 8, COL_CARD);
  tft.drawRoundRect(10, 28, 300, 72, 8, COL_GOLD);

  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_CARD);
  tft.drawString("เกมส่งโทรเลขรหัสมอร์ส", 160, 44);

  if (wifiConnected) {
    tft.setTextColor(TFT_GREEN, COL_CARD);
    tft.drawString("Wi-Fi: " + savedWifiSsid + " (" + WiFi.localIP().toString() + ")", 160, 66);
  } else {
    tft.setTextColor(TFT_YELLOW, COL_CARD);
    tft.drawString("ยังไม่ต่อ Wi-Fi (AP: " + String(AP_SSID) + ")", 160, 66);
  }

  tft.setTextColor(TFT_LIGHTGREY, COL_CARD);
  tft.drawString(toThaiNum(era.dateStr) + " | " + toThaiNum(era.shortTime), 160, 86);

  // ปุ่ม 1: เข้าเกมส่งโทรเลข (ขนาดและตำแหน่งเดียวกับกล่องเกมส่งโทรเลขด้านบน: x=10, w=300)
  tft.fillRoundRect(10, 112, 300, 48, 8, COL_GOLD);
  tft.setTextColor(TFT_BLACK, COL_GOLD);
  tft.drawString("เข้าเกมส่งโทรเลข", 160, 136);

  // ปุ่ม 2: ตั้งค่าเชื่อมต่อ Wi-Fi (ขนาดและตำแหน่งเดียวกับกล่องด้านบน: x=10, w=300)
  tft.fillRoundRect(10, 172, 300, 48, 8, COL_KEY_FN);
  tft.drawRoundRect(10, 172, 300, 48, 8, COL_GOLD);
  tft.setTextColor(COL_GOLD, COL_KEY_FN);
  tft.drawString("ตั้งค่าเชื่อมต่อ Wi-Fi", 160, 196);
}

// หน้าตั้งค่า Wi-Fi: แสดง QR Code เปิดหน้า /wifi บนมือถือเพื่อเลือก Wi-Fi และกรอกรหัสเอง
void drawWifiScreen() {
  tft.fillScreen(COL_BG);
  drawTopBar();

  selectFont(FONT_UI);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("ตั้งค่าเชื่อมต่อ Wi-Fi", 10, 40);
  tft.drawFastHLine(10, 52, 166, COL_GOLD);

  tft.setTextColor(TFT_WHITE, COL_BG);
  if (apModeActive) {
    tft.drawString("๑. เกาะ Wi-Fi: " + String(AP_SSID), 10, 72);
    tft.drawString("๒. สแกน QR ด้านขวา", 10, 96);
    tft.drawString("๓. เลือก Wi-Fi + ใส่รหัส", 10, 120);
  } else {
    tft.drawString("๑. เชื่อม Wi-Fi เดียวกัน", 10, 72);
    tft.drawString("๒. สแกน QR ด้านขวา", 10, 96);
    tft.drawString("๓. เปลี่ยน Wi-Fi ได้เลย", 10, 120);
  }

  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString(remoteUrl + "/wifi", 10, 152);

  // QR Code ชี้ไปที่ /wifi
  if (remoteUrl.length() > 0) {
    drawQrBoxAt(remoteUrl + "/wifi", 188, 30, 122);
  }
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("สแกนตั้งค่า Wi-Fi", 249, 168);

  // ปุ่มกลับเมนูหลัก (วางฝั่งขวา กดติดง่าย)
  tft.fillRoundRect(160, 194, 152, 36, 8, COL_KEY_FN);
  tft.drawRoundRect(160, 194, 152, 36, 8, COL_GOLD);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("กลับเมนูหลัก", 236, 212);
}

// วาดเฉพาะ 3 กล่องข้อมูล (ชื่อผู้ส่ง / ชื่อผู้รับ / ข้อความ) อัปเดตสดแบบไม่กระพริบ
void drawFormFieldsOnly() {
  selectFont(FONT_UI);

  const char* labels[3] = { "ชื่อผู้ส่ง:", "ชื่อผู้รับ:", "ข้อความ:" };
  const char* placeholders[3] = {
    "รอรับชื่อผู้ส่ง...",
    "รอรับชื่อผู้รับ...",
    "รอรับข้อความ..."
  };

  for (int i = 0; i < 3; i++) {
    int y = 56 + i * 42;
    bool hasVal = (fields[i].length() > 0);
    uint16_t bg = hasVal ? COL_CARD_FOCUS : COL_CARD;
    uint16_t border = hasVal ? COL_GOLD : 0x3186;
    tft.fillRoundRect(10, y, 300, 35, 7, bg);
    tft.drawRoundRect(10, y, 300, 35, 7, border);

    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(COL_GOLD, bg);
    tft.drawString(labels[i], 18, y + 18);

    if (hasVal) {
      tft.setTextColor(TFT_WHITE, bg);
      tft.drawString(fitPreview(fields[i], 216), 86, y + 18);
    } else {
      tft.setTextColor(0x7BEF, bg);
      tft.drawString(placeholders[i], 86, y + 18);
    }
  }
}

// หน้าแรกของเกม: หัวข้อใหญ่ "ระบบโทรเลขกรมอัยการ" + 3 ช่องข้อมูล + 2 ปุ่มล่างขนาดกะทัดรัด
void drawFormScreen() {
  tft.fillScreen(COL_BG);

  // หัวข้อใหญ่กลางด้านบน (ไม่ต้องเบียดมุมบน)
  selectFont(FONT_UI_TITLE);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("ระบบโทรเลขกรมอัยการ", 160, 26);
  tft.drawFastHLine(24, 46, 272, COL_GOLD);

  drawFormFieldsOnly();

  // แถบปุ่มล่างกะทัดรัด (y=194, h=34)
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);

  tft.fillRoundRect(14, 194, 102, 34, 7, COL_KEY_FN);
  tft.drawRoundRect(14, 194, 102, 34, 7, 0x4208);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("กลับไปที่เมนู", 65, 211);

  tft.fillRoundRect(126, 194, 180, 34, 7, COL_GOLD);
  tft.setTextColor(TFT_BLACK, COL_GOLD);
  tft.drawString("ส่งไปเครื่องเคาะ", 216, 211);
}

void drawKeyingScreen() {
  tft.fillScreen(COL_BG);
  drawTopBar();
  selectFont(FONT_UI);

  tft.fillRoundRect(8, 26, 304, 20, 4, COL_CARD);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_CARD);
  String fromDisp = fields[FIELD_SENDER].length() ? fields[FIELD_SENDER] : "ไม่ระบุ";
  String toDisp = fields[FIELD_RECEIVER].length() ? fields[FIELD_RECEIVER] : "ไม่ระบุ";
  tft.drawString(fitPreview("จาก: " + fromDisp, 148) + "  " + fitPreview("ถึง: " + toDisp, 148), 160, 36);

  tft.drawRect(8, 50, 304, 6, 0x3186);
  int pct = (stepCount > 0) ? (curStepIdx * 302) / stepCount : 0;
  tft.fillRect(9, 51, pct, 4, COL_GOLD);

  tft.drawRoundRect(14, 62, 292, 110, 8, COL_GOLD);
  if (curStepIdx < stepCount) {
    selectFont(FONT_UI_BIG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, COL_BG);
    tft.drawString(steps[curStepIdx].glyph, 160, 94);

    String code = steps[curStepIdx].code;
    int totalW = 0;
    for (size_t j = 0; j < code.length(); j++) totalW += (code[j] == '.' ? 14 : 32) + 8;
    int x = (320 - totalW) / 2;
    int y = 142;

    for (size_t j = 0; j < code.length(); j++) {
      uint16_t col = TFT_DARKGREY;
      if ((int)j < curSymIdx) col = TFT_GREEN;
      else if ((int)j == curSymIdx) col = TFT_WHITE;

      if (code[j] == '.') {
        tft.fillCircle(x + 7, y, 6, col);
        x += 22;
      } else {
        tft.fillRoundRect(x, y - 5, 32, 10, 4, col);
        x += 40;
      }
    }
  }

  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_LIGHTGREY, COL_BG);
  tft.drawString("กดสั้น = จุด (.)  |  กดค้าง = ขีด (-)", 160, 186);

  tft.fillRoundRect(8, 204, 92, 28, 5, COL_KEY_FN);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("แก้ไข", 54, 218);

  tft.fillRoundRect(108, 204, 104, 28, 5, COL_GOLD);
  tft.setTextColor(TFT_BLACK, COL_GOLD);
  tft.drawString("กดเคาะ (จอ)", 160, 218);

  tft.fillRoundRect(220, 204, 92, 28, 5, COL_KEY_FN);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("ดูใบโทรเลข", 266, 218);
}

// เข้ารหัส Base64URL (ไม่มี padding =) ช่วยย่อ URL ภาษาไทยให้สั้นลงกว่า 2 เท่า สแกน QR ติดทันที!
String base64UrlEncode(const String& input) {
  static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  const uint8_t* data = (const uint8_t*)input.c_str();
  size_t len = input.length();
  String out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    uint32_t v = ((uint32_t)data[i]) << 16;
    if (i + 1 < len) v |= ((uint32_t)data[i + 1]) << 8;
    if (i + 2 < len) v |= (uint32_t)data[i + 2];
    out += B64[(v >> 18) & 0x3F];
    out += B64[(v >> 12) & 0x3F];
    if (i + 1 < len) out += B64[(v >> 6) & 0x3F];
    if (i + 2 < len) out += B64[v & 0x3F];
  }
  return out;
}

void buildCurrentSlipRecord() {
  int y, mo, d, h, mi;
  time_t ep;
  getDateTimeNow(y, mo, d, h, mi, ep);
  ThaiEraTime era = formatThaiEraTime(y, mo, d, h, mi);

  int seq = nextSlipSerialNVS(era.rsYear);
  char sBuf[24];
  snprintf(sBuf, sizeof(sBuf), "NO.%04d/%04d", seq, era.rsYear);

  lastSlip.seqNum = seq;
  lastSlip.rsYear = era.rsYear;
  lastSlip.epoch = ep;
  lastSlip.serialAscii = String(sBuf);
  lastSlip.serialThai = formatSlipSerialThai(seq, era.rsYear);
  String emptyLbl = (currentLang == "en") ? "Anonymous" : "ไม่ระบุ";
  lastSlip.sender = fields[FIELD_SENDER].length() ? fields[FIELD_SENDER] : emptyLbl;
  lastSlip.receiver = fields[FIELD_RECEIVER].length() ? fields[FIELD_RECEIVER] : emptyLbl;
  lastSlip.message = fields[FIELD_MESSAGE];
  lastSlip.officerName = getActiveOfficerName(seq);
  lastSlip.dateStr = toThaiNum(era.dateStr);
  lastSlip.fullTime = toThaiNum(era.fullTime);
  lastSlip.lang = currentLang;

  // หากยังไม่ได้ตั้งค่า GitHub Pages จริง ให้ชี้ QR มาที่ /slip บนบอร์ด ESP32 โดยตรง (ไม่ติด 404!)
  String baseUrl = savedQrBaseUrl;
  if (baseUrl.length() < 8 || baseUrl.indexOf("YOUR_GITHUB_USER") >= 0) {
    baseUrl = remoteUrl + "/slip";
  }
  // บีบอัดข้อมูลด้วย Base64URL (?b=...) ทำให้ QR เล็กลงกว่า 2 เท่าและไม่ล้น Buffer แน่นอน
  auto cleanPipe = [](String s) { s.replace("|", " "); return s; };
  String fShort = fields[FIELD_SENDER].length() ? cleanPipe(lastSlip.sender) : "";
  String tShort = fields[FIELD_RECEIVER].length() ? cleanPipe(lastSlip.receiver) : "";
  String mShort = cleanPipe(lastSlip.message);
  String oShort = cleanPipe(lastSlip.officerName);
  String lShort = (currentLang == "en") ? "en" : "";
  String packed = String(seq) + "|" +
                  (ep > 0 ? String((unsigned long)ep) : "") + "|" +
                  fShort + "|" + tShort + "|" + mShort + "|" + oShort + "|" + lShort;
  lastSlip.qrUrl = baseUrl + "?b=" + base64UrlEncode(packed);
}

void drawSlipScreen(bool createNewRecord, bool autoReplay) {
  if (createNewRecord) {
    buildCurrentSlipRecord();
    saveBackupLog(lastSlip);
  }

  tft.fillScreen(COL_BG);
  drawTopBar();

  // กระดาษโทรเลขเก่า ท. 102 — ใช้ฟอนต์พิมพ์ดีดไทย pspimpdeedIISM + ลายเซ็น SOV_300
  tft.fillRoundRect(6, 24, 308, 177, 3, COL_PAPER);
  tft.drawRect(8, 26, 304, 173, COL_PAPER_EDGE);

  selectFont(FONT_SLIP);
  tft.setTextColor(COL_INK, COL_PAPER);
  tft.setTextDatum(ML_DATUM);
  tft.drawString("พิพิธภัณฑ์อัยการไทย - กรมอัยการ", 13, 35);
  tft.setTextDatum(MR_DATUM);
  tft.drawString(lastSlip.serialThai, 306, 35);
  tft.drawFastHLine(12, 44, 296, COL_INK);

  tft.setTextDatum(ML_DATUM);
  tft.drawString(lastSlip.dateStr + " | " + lastSlip.fullTime, 13, 53);

  tft.drawRect(12, 62, 296, 18, COL_PAPER_EDGE);
  tft.drawString(fitPreview("ผู้ส่ง: " + lastSlip.sender, 140), 16, 71);
  tft.drawString(fitPreview("ผู้รับ: " + lastSlip.receiver, 140), 164, 71);

  // ข้อความหลักกลางใบ (ฟอนต์พิมพ์ดีดใหญ่)
  selectFont(FONT_SLIP_BIG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_INK, COL_PAPER);
  if (tft.textWidth(lastSlip.message) > 288) selectFont(FONT_SLIP);
  tft.drawString(fitPreview(lastSlip.message, 288), 160, 104);
  tft.drawFastHLine(12, 126, 296, COL_PAPER_EDGE);

  // ลายเซ็นหมึกดำ SOV_300 จากรายชื่อเจ้าหน้าที่ (เวียนหรือล็อกคนเดียวตามตั้งค่า /officers)
  selectFont(FONT_SIGN);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(0x0841, COL_PAPER);
  if (tft.textWidth(lastSlip.officerName) > 116) selectFont(FONT_SLIP);
  tft.drawString(fitPreview(lastSlip.officerName, 116), 178, 158);
  tft.drawFastHLine(126, 178, 104, COL_PAPER_EDGE);

  selectFont(FONT_SLIP);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_INK, COL_PAPER);
  tft.drawString("เจ้าหน้าที่รับส่งโทรเลข", 178, 188);

  // ตราประทับวงกลมสีแดง
  tft.drawCircle(274, 163, 29, COL_STAMP);
  tft.drawCircle(274, 163, 25, COL_STAMP);
  tft.setTextColor(COL_STAMP, COL_PAPER);
  tft.drawString("อัยการไทย", 274, 151);
  tft.drawString("ร.ศ." + toThaiNum(String(lastSlip.rsYear)), 274, 163);
  tft.drawString("ส่งแล้ว", 274, 176);

  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(COL_INK, COL_PAPER);
  tft.drawString("ใบโทรเลขที่ระลึก", 13, 188);

  // ปุ่มควบคุมด้านล่าง (ใช้ฟอนต์ Sarabun อ่านง่าย)
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.fillRoundRect(8, 206, 94, 28, 5, COL_KEY_FN);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("ทวนเสียง", 55, 220);

  tft.fillRoundRect(108, 206, 104, 28, 5, COL_GOLD);
  tft.setTextColor(TFT_BLACK, COL_GOLD);
  tft.drawString("QR โหลดรูป", 160, 220);

  tft.fillRoundRect(218, 206, 94, 28, 5, COL_KEY_FN);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("ฉบับใหม่", 265, 220);

  if (autoReplay) {
    replayCounter++; // แจ้งรีโมทโทรศัพท์ให้เล่นเสียงทวนรหัสมอร์สพร้อมกัน
    replayAllMorse();
  }
}

// หน้าแสดง QR Code แบบเต็มความสูงจอ (ซ้าย 75% = QR ใหญ่เต็มตา, ขวา 25% = คำอธิบาย + ปุ่มปิด)
void drawQrScreen() {
  tft.fillScreen(COL_BG);

  // ตารางความจุจริงของ QR Code (Byte mode, ECC_LOW) เวอร์ชัน 4..20 — ไม่มีวันล้น Buffer!
  static const uint16_t QR_CAP_LOW[] = {
    0, 17, 32, 53, 78, 106, 134, 154, 192, 230, 271, 321, 367, 425, 458, 520, 586, 644, 718, 792, 858
  };
  int len = lastSlip.qrUrl.length();
  uint8_t ver = 4;
  while (ver < 20 && len > (int)QR_CAP_LOW[ver]) ver++;

  QRCode qrcode;
  uint8_t* qrData = len <= QR_CAP_LOW[ver] ? (uint8_t*)malloc(qrcode_getBufferSize(ver)) : nullptr;
  if (!qrData || qrcode_initText(&qrcode, qrData, ver, ECC_LOW, lastSlip.qrUrl.c_str()) < 0) {
    free(qrData);
    selectFont(FONT_UI);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_RED, COL_BG);
    tft.drawString("สร้าง QR ไม่สำเร็จ", 160, 120);
    return;
  }


  // ฝั่งซ้าย 75% (พื้นที่ 240x240) — เว้นขอบขาว Quiet Zone ให้กว้างพอเพื่อให้กล้องมือถือสแกนติดทันที
  int maxBox = 236;
  int minPad = 10;
  int scale = max(2, (maxBox - minPad * 2) / qrcode.size);
  int qrPx = qrcode.size * scale;
  int pad = max(8, min(14, (maxBox - qrPx) / 2));
  int boxW = qrPx + pad * 2;
  int startX = (240 - boxW) / 2;
  int startY = (240 - boxW) / 2;

  tft.fillRoundRect(startX, startY, boxW, boxW, 6, TFT_WHITE);

  for (uint8_t y = 0; y < qrcode.size; y++) {
    for (uint8_t x = 0; x < qrcode.size; x++) {
      if (qrcode_getModule(&qrcode, x, y)) {
        tft.fillRect(startX + pad + x * scale, startY + pad + y * scale, scale, scale, TFT_BLACK);
      }
    }
  }
  free(qrData);

  // ฝั่งขวา 25% (x=240..319, กึ่งกลาง x=280) — รายละเอียด + ปุ่มปิด
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("สแกน QR", 280, 44);

  tft.setTextColor(TFT_WHITE, COL_BG);
  tft.drawString("โหลดใบ", 280, 72);
  tft.drawString("โทรเลข", 280, 94);
  tft.drawString("ที่ระลึก", 280, 116);

  tft.setTextColor(COL_GOLD, COL_BG);
  tft.drawString("(PNG)", 280, 142);

  tft.fillRoundRect(246, 186, 68, 40, 8, COL_KEY_FN);
  tft.drawRoundRect(246, 186, 68, 40, 8, COL_GOLD);
  tft.setTextColor(TFT_WHITE, COL_KEY_FN);
  tft.drawString("ปิด", 280, 206);
}

// ============================================================================
// KEYING & TOUCH INTERACTION HANDLERS
// ============================================================================
void startKeyingFromForm() {
  buildSequence(fields[FIELD_MESSAGE]);
  if (stepCount == 0) {
    drawFormFieldsOnly();
    selectFont(FONT_UI);
    tft.fillRoundRect(10, 140, 300, 35, 7, TFT_RED);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_RED);
    tft.drawString("กรุณาพิมพ์ข้อความบนมือถือก่อนครับ", 160, 158);
    playErrorTone();
    return;
  }
  currentScreen = SCREEN_KEYING;
  drawKeyingScreen();
}

void resetForNewVisitor() {
  fields[FIELD_SENDER] = "";
  fields[FIELD_RECEIVER] = "";
  fields[FIELD_MESSAGE] = "";
  activeField = FIELD_SENDER;
  currentScreen = SCREEN_FORM;
  drawFormScreen();
}

// ============================================================================
// ATTRACT MODE (แอนิเมชันเรียกผู้เข้าชมแบบเงียบ พร้อมไฟกะพริบจังหวะมอร์ส)
// ============================================================================
struct AttractItem {
  const char* text;
  const char* morse;
};
static const AttractItem ATTRACT_ITEMS[] = {
  { "ขอความเป็นธรรม", "-.-. --- -.-. .- --" },
  { "สวัสดี ร.ศ. ๒๔๕", "... .-- -.. ..--- ....- ....." },
  { "แจ้งเหตุด่วน", "-.-. .... -.. .-- -." },
  { "JUSTICE • OAG", ".--- ..- ... - .. -.-. ." }
};
constexpr int ATTRACT_COUNT = sizeof(ATTRACT_ITEMS) / sizeof(ATTRACT_ITEMS[0]);
int attractItemIdx = 0;
int attractCharIdx = 0;
bool attractLampOn = false;
unsigned long attractNextTickMs = 0;
unsigned long attractSlideMs = 0;
bool attractCtaBright = true;

void drawAttractLamp(bool on) {
  int cx = 160, cy = 62;
  if (on) {
    tft.fillCircle(cx, cy, 20, 0x7800);
    tft.fillCircle(cx, cy, 14, TFT_RED);
    tft.fillCircle(cx - 4, cy - 4, 4, 0xFDB8);
  } else {
    tft.fillCircle(cx, cy, 20, COL_CARD);
    tft.drawCircle(cx, cy, 19, COL_GOLD);
    tft.fillCircle(cx, cy, 12, 0x3000);
  }
}

void drawAttractMorseLine(const char* morse, int activeIdx) {
  tft.fillRect(14, 134, 292, 26, COL_CARD);
  int len = strlen(morse);
  int totalW = 0;
  for (int i = 0; i < len; i++) {
    if (morse[i] == '.') totalW += 10;
    else if (morse[i] == '-') totalW += 20;
    else totalW += 8;
  }
  int x = max(18, (320 - totalW) / 2);
  for (int i = 0; i < len && x < 302; i++) {
    uint16_t col = (i < activeIdx) ? COL_GOLD : ((i == activeIdx && attractLampOn) ? TFT_RED : 0x528A);
    if (morse[i] == '.') {
      tft.fillCircle(x + 3, 147, 3, col);
      x += 10;
    } else if (morse[i] == '-') {
      tft.fillRoundRect(x, 144, 15, 6, 3, col);
      x += 20;
    } else {
      x += 8;
    }
  }
}

void drawAttractCta(bool bright) {
  uint16_t bg = bright ? COL_GOLD : 0x8340;
  tft.fillRoundRect(14, 186, 292, 42, 10, bg);
  tft.drawRoundRect(14, 186, 292, 42, 10, TFT_WHITE);
  selectFont(FONT_UI);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_BLACK, bg);
  tft.drawString("กดปุ่มแดง เพื่อส่งโทรเลข ร.ศ. ๒๔๕", 160, 207);
}

void drawAttractScreen() {
  tft.fillScreen(COL_BG);
  drawTopBar();

  tft.fillRoundRect(10, 28, 300, 148, 10, COL_CARD);
  tft.drawRoundRect(10, 28, 300, 148, 10, COL_GOLD);

  attractCharIdx = 0;
  attractLampOn = false;
  attractNextTickMs = millis() + 250;
  attractSlideMs = millis();
  attractCtaBright = true;

  drawAttractLamp(false);

  selectFont(FONT_UI_TITLE);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, COL_CARD);
  tft.drawString(ATTRACT_ITEMS[attractItemIdx].text, 160, 106);

  drawAttractMorseLine(ATTRACT_ITEMS[attractItemIdx].morse, -1);
  drawAttractCta(true);
}

void updateAttractAnimation() {
  if (currentScreen != SCREEN_ATTRACT || isScreenDimmed) {
    if (attractLampOn) {
      attractLampOn = false;
      stopMorseTone();
    }
    return;
  }
  unsigned long now = millis();
  if (now < attractNextTickMs) return;

  const char* morse = ATTRACT_ITEMS[attractItemIdx].morse;
  int len = strlen(morse);

  if (attractCharIdx >= len) {
    if (now - attractSlideMs < 5500) {
      attractCtaBright = !attractCtaBright;
      drawAttractCta(attractCtaBright);
      attractNextTickMs = now + 550;
      return;
    }
    attractItemIdx = (attractItemIdx + 1) % ATTRACT_COUNT;
    drawAttractScreen();
    return;
  }

  char ch = morse[attractCharIdx];
  if (ch == ' ') {
    attractLampOn = false;
    stopMorseTone();
    drawAttractLamp(false);
    attractCharIdx++;
    attractNextTickMs = now + 180;
    return;
  }

  if (!attractLampOn) {
    attractLampOn = true;
    drawAttractLamp(true);
    drawAttractMorseLine(morse, attractCharIdx);
    uint16_t dur = (ch == '-' ? 260 : 110);
    if (attractSoundEnabled) {
      playTimedTone(TONE_FREQ_HZ, dur - 15);
    }
    attractNextTickMs = now + dur;
  } else {
    attractLampOn = false;
    stopMorseTone();
    drawAttractLamp(false);
    attractCharIdx++;
    drawAttractMorseLine(morse, attractCharIdx);
    attractNextTickMs = now + 110;
  }
}

void handleMorseKeyRelease(unsigned long durationMs) {
  if (currentScreen == SCREEN_ATTRACT || currentScreen == SCREEN_MENU) {
    currentScreen = SCREEN_FORM;
    drawFormScreen();
    return;
  }
  if (currentScreen == SCREEN_FORM) {
    startKeyingFromForm();
    return;
  }
  if (currentScreen == SCREEN_SLIP) {
    currentScreen = SCREEN_QR;
    drawQrScreen();
    return;
  }
  if (currentScreen == SCREEN_QR) {
    resetForNewVisitor();
    return;
  }

  if (currentScreen == SCREEN_KEYING && curStepIdx < stepCount) {
    char typed = (durationMs >= DOT_DASH_MS) ? '-' : '.';
    char expected = steps[curStepIdx].code[curSymIdx];

    if (typed == expected) {
      curSymIdx++;
      if (curSymIdx >= (int)steps[curStepIdx].code.length()) {
        curStepIdx++;
        curSymIdx = 0;
      }
      if (curStepIdx >= stepCount) {
        currentScreen = SCREEN_SLIP;
        drawSlipScreen(true, true);
      } else {
        drawKeyingScreen();
      }
    } else {
      playErrorTone();
      selectFont(FONT_UI);
      tft.fillRect(20, 177, 280, 19, TFT_RED);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_WHITE, TFT_RED);
      tft.drawString(expected == '.' ? "กดยาวไป! ลองกดสั้น (.)" : "กดสั้นไป! ลองกดค้าง (-)", 160, 186);
    }
  }
}

void handleMenuTouch(int x, int y) {
  (void)x;
  if (y >= 104 && y <= 164) {
    currentScreen = SCREEN_FORM;
    drawFormScreen();
  } else if (y >= 166 && y <= 230) {
    currentScreen = SCREEN_WIFI;
    drawWifiScreen();
  }
}

void handleWifiTouch(int x, int y) {
  (void)x;
  if (y >= 184) {
    currentScreen = SCREEN_MENU;
    drawMenuScreen();
  }
}

void handleFormTouch(int x, int y) {
  if (y >= 188) {
    if (x < 120) {
      currentScreen = SCREEN_MENU;
      drawMenuScreen();
    } else {
      startKeyingFromForm();
    }
  }
}

void handleSlipTouch(int x, int y) {
  if (y < 204) return;
  if (x < 105) {
    replayCounter++;
    replayAllMorse();
  } else if (x < 215) {
    currentScreen = SCREEN_QR;
    drawQrScreen();
  } else {
    resetForNewVisitor();
  }
}

void handleSerialCommands() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  cmd.toUpperCase();

  if (cmd == "LOG" && fsReady) {
    File f = LittleFS.open("/telegraph_log.csv", FILE_READ);
    if (f) {
      Serial.println("--- BEGIN TELEGRAPH CSV LOG ---");
      while (f.available()) Serial.write(f.read());
      Serial.println("--- END TELEGRAPH CSV LOG ---");
      f.close();
    }
  } else if (cmd == "RESET_SEQ") {
    resetSlipSeqNVS();
    Serial.println("[NVS] Slip counter reset to 0.");
  } else if (cmd == "CLEAR_LOG" && fsReady) {
    LittleFS.remove("/telegraph_log.csv");
    Serial.println("[FS] /telegraph_log.csv cleared.");
  } else if (cmd == "CAL") {
    runTouchCalibration();
    drawFormScreen();
  }
}

static constexpr const char* OTA_STAFF_PIN = "1234";
static bool otaPinOk = false;
static bool otaUploadOk = false;
static String otaErrorMsg = "";
static File otaSingleFile;
static String otaSinglePath = "";
static size_t otaSingleBytes = 0;

bool isBoardBusy() {
  return (currentScreen == SCREEN_KEYING || currentScreen == SCREEN_SLIP || currentScreen == SCREEN_QR);
}

bool checkOtaPin() {
  return webServer.arg("pin") == OTA_STAFF_PIN;
}

void pauseAudioForOta() {
  audioGate = false;
  audioAutoStopSamples = 0;
  if (audioTimer) timerStop(audioTimer);
}

void resumeAudioAfterOta() {
  if (audioTimer) timerStart(audioTimer);
}

bool downloadUrlToLittleFS(const String& url, const String& localPath, size_t& bytesOut, String& errOut) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(15000);
  if (!http.begin(client, url)) {
    errOut = "เริ่มเชื่อมต่อ HTTPS ไม่ได้";
    return false;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    errOut = "HTTP " + String(code) + " (" + localPath + ")";
    http.end();
    return false;
  }
  String tmpPath = localPath + ".tmp";
  File f = LittleFS.open(tmpPath, "w");
  if (!f) {
    errOut = "เปิดไฟล์เขียนไม่ได้: " + tmpPath;
    http.end();
    return false;
  }
  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[1024];
  int remaining = http.getSize();
  bytesOut = 0;
  unsigned long lastDataMs = millis();
  while (http.connected() && (remaining > 0 || remaining == -1)) {
    size_t avail = stream->available();
    if (avail) {
      size_t toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
      int n = stream->readBytes(buf, toRead);
      if (n > 0) {
        if (f.write(buf, n) != (size_t)n) {
          f.close();
          LittleFS.remove(tmpPath);
          http.end();
          errOut = "เขียนไฟล์ไม่ครบ (พื้นที่อาจเต็ม)";
          return false;
        }
        bytesOut += n;
        if (remaining > 0) remaining -= n;
        lastDataMs = millis();
      }
    } else {
      if (millis() - lastDataMs > 8000) break;
      delay(2);
    }
  }
  f.close();
  http.end();
  if (bytesOut == 0 || (remaining > 0)) {
    LittleFS.remove(tmpPath);
    errOut = "ดาวน์โหลดไม่สมบูรณ์ (" + localPath + ")";
    return false;
  }
  LittleFS.remove(localPath);
  LittleFS.rename(tmpPath, localPath);
  return true;
}

bool performGithubFirmwareOta(const String& url, String& errOut) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(20000);
  if (!http.begin(client, url)) {
    errOut = "เชื่อมต่อ GitHub ไม่ได้";
    return false;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    errOut = "ไม่พบไฟล์เฟิร์มแวร์บน GitHub (HTTP " + String(code) + ")";
    http.end();
    return false;
  }
  int totalLen = http.getSize();
  if (totalLen <= 0) {
    errOut = "ไม่ทราบขนาดไฟล์เฟิร์มแวร์";
    http.end();
    return false;
  }
  pauseAudioForOta();
  if (!Update.begin((size_t)totalLen, U_FLASH)) {
    errOut = Update.errorString();
    http.end();
    resumeAudioAfterOta();
    return false;
  }
  WiFiClient* stream = http.getStreamPtr();
  size_t written = Update.writeStream(*stream);
  http.end();
  if (written != (size_t)totalLen) {
    Update.abort();
    errOut = "เขียนไม่ครบ (" + String(written) + "/" + String(totalLen) + ")";
    resumeAudioAfterOta();
    return false;
  }
  if (!Update.end(true) || Update.hasError()) {
    errOut = Update.errorString();
    resumeAudioAfterOta();
    return false;
  }
  return true;
}

void setupWebRemote() {
  webServer.on("/", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/remote.html")) {
      File f = LittleFS.open("/remote.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(200, "text/plain; charset=utf-8", "OAG Telegraph Web Remote Ready");
    }
  });

  webServer.on("/api/draft", HTTP_POST, []() {
    recordActivity();
    // โหมดความลับแบบ A: หากคิวก่อนหน้ายังเคาะ/ดูใบโทรเลข/สแกน QR อยู่ ห้ามทับข้อมูลที่กำลังใช้งาน
    if (isBoardBusy()) {
      webServer.send(200, "application/json", "{\"ok\":false,\"busy\":true}");
      return;
    }
    fields[FIELD_SENDER] = readGameField("sender");
    fields[FIELD_RECEIVER] = readGameField("receiver");
    fields[FIELD_MESSAGE] = readGameField("message");
    if (webServer.hasArg("lang")) {
      currentLang = (webServer.arg("lang") == "en") ? "en" : "th";
    }
    webServer.send(200, "application/json", "{\"ok\":true}");
    if (currentScreen == SCREEN_MENU || currentScreen == SCREEN_ATTRACT) {
      currentScreen = SCREEN_FORM;
      drawFormScreen();
    } else if (currentScreen == SCREEN_FORM) {
      drawFormFieldsOnly();
    }
  });

  webServer.on("/api/send", HTTP_POST, []() {
    recordActivity();
    bool forceSend = (webServer.arg("force") == "1");
    if (isBoardBusy() && !forceSend) {
      webServer.send(409, "application/json", "{\"ok\":false,\"busy\":true,\"error\":\"รอคิวก่อนหน้าส่งเสร็จก่อนครับ\"}");
      return;
    }
    String s = readGameField("sender");
    String r = readGameField("receiver");
    String m = readGameField("message");
    if (webServer.hasArg("lang")) {
      currentLang = (webServer.arg("lang") == "en") ? "en" : "th";
    }
    if (m.length() == 0) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"กรุณากรอกข้อความ\"}");
      return;
    }
    fields[FIELD_SENDER] = s;
    fields[FIELD_RECEIVER] = r;
    fields[FIELD_MESSAGE] = m;
    buildSequence(fields[FIELD_MESSAGE]);
    if (stepCount == 0) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"ไม่พบรหัสมอร์สของข้อความนี้\"}");
      return;
    }
    webServer.send(200, "application/json", "{\"ok\":true}");
    currentScreen = SCREEN_KEYING;
    drawKeyingScreen();
  });

  webServer.on("/api/action", HTTP_POST, []() {
    recordActivity();
    String cmd = webServer.arg("cmd");
    webServer.send(200, "application/json", "{\"ok\":true}");
    if (cmd == "new") {
      resetForNewVisitor();
    } else if (cmd == "replay" && stepCount > 0) {
      replayCounter++;
      replayAllMorse();
    } else if (cmd == "qr" && lastSlip.qrUrl.length() > 0) {
      currentScreen = SCREEN_QR;
      drawQrScreen();
    } else if (cmd == "skip" && currentScreen == SCREEN_KEYING) {
      currentScreen = SCREEN_SLIP;
      drawSlipScreen(true, true);
    }
  });

  // หน้าจัดการรายชื่อเจ้าหน้าที่ (เพิ่ม/ลบ/เวียน/ล็อกคนเดียว)
  webServer.on("/officers", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/officers.html")) {
      File f = LittleFS.open("/officers.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "officers.html not found");
    }
  });

  webServer.on("/api/officers", HTTP_GET, []() {
    String json = "{\"mode\":\"" + String(officerLockMode ? "lock" : "rotate") +
                  "\",\"lockIdx\":" + String(officerLockIdx) + ",\"list\":[";
    for (int i = 0; i < officerCount; i++) {
      String nm = officerNames[i];
      nm.replace("\"", "\\\"");
      if (i > 0) json += ",";
      json += "\"" + nm + "\"";
    }
    json += "]}";
    webServer.send(200, "application/json", json);
  });

  webServer.on("/api/officers", HTTP_POST, []() {
    String raw = webServer.arg("list");
    bool lockMode = (webServer.arg("mode") == "lock");
    int lockIdx = webServer.arg("lockIdx").toInt();
    saveOfficerConfig(raw, lockMode, lockIdx);
    webServer.send(200, "application/json", "{\"ok\":true}");
  });

  webServer.on("/wifi", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/wifi.html")) {
      File f = LittleFS.open("/wifi.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "wifi.html not found");
    }
  });

  webServer.on("/api/scan", HTTP_GET, []() {
    if (cachedScanJson.length() > 4) {
      webServer.send(200, "application/json", cachedScanJson);
      return;
    }
    int n = WiFi.scanNetworks();
    String json = "[";
    int added = 0;
    for (int i = 0; i < n && added < 15; i++) {
      String s = WiFi.SSID(i);
      if (s.length() == 0) continue;
      if (json.indexOf("\"" + s + "\"") >= 0) continue;
      s.replace("\"", "\\\"");
      if (added > 0) json += ",";
      json += "{\"ssid\":\"" + s + "\",\"rssi\":" + String(WiFi.RSSI(i)) + "}";
      added++;
    }
    json += "]";
    WiFi.scanDelete();
    cachedScanJson = json;
    webServer.send(200, "application/json", cachedScanJson);
  });

  webServer.on("/api/wifi", HTTP_GET, []() {
    String s = savedWifiSsid; s.replace("\"", "\\\"");
    String q = savedQrBaseUrl; q.replace("\"", "\\\"");
    webServer.send(200, "application/json", "{\"ssid\":\"" + s + "\",\"qrBase\":\"" + q + "\"}");
  });

  webServer.on("/api/wifi", HTTP_POST, []() {
    String s = webServer.arg("ssid"); s.trim();
    String p = webServer.arg("pass");
    String q = webServer.arg("qrBase"); q.trim();
    if (s.length() == 0) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"กรุณากรอกชื่อ Wi-Fi\"}");
      return;
    }
    saveWiFiConfig(s, p, q);
    webServer.send(200, "application/json", "{\"ok\":true}");
    delay(400);
    ESP.restart();
  });

  // หน้าจัดการประวัติใบโทรเลขย้อนหลัง (ดู/เปิด PNG/ลบทีละรายการ/ล้างทั้งหมด/รีเซ็ตเลขที่)
  webServer.on("/logs", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/logs.html")) {
      File f = LittleFS.open("/logs.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "logs.html not found");
    }
  });

  webServer.on("/api/logs", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    if (webServer.arg("download") == "1") {
      webServer.sendHeader("Content-Disposition", "attachment; filename=\"telegraph_log.csv\"");
    }
    if (fsReady && LittleFS.exists("/telegraph_log.csv")) {
      File f = LittleFS.open("/telegraph_log.csv", "r");
      webServer.streamFile(f, "text/csv; charset=utf-8");
      f.close();
    } else {
      webServer.send(200, "text/csv; charset=utf-8", "epoch,serial,date_rs,thai_time,sender,receiver,message,officer\n");
    }
  });

  webServer.on("/api/logs/meta", HTTP_GET, []() {
    size_t sz = 0;
    if (fsReady && LittleFS.exists("/telegraph_log.csv")) {
      File f = LittleFS.open("/telegraph_log.csv", "r");
      if (f) { sz = f.size(); f.close(); }
    }
    String q = savedQrBaseUrl; q.replace("\"", "\\\"");
    String json = "{\"seq\":" + String(getCurrentSlipSeqNVS()) +
                  ",\"bytes\":" + String((unsigned long)sz) +
                  ",\"qrBase\":\"" + q + "\"}";
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.send(200, "application/json", json);
  });

  webServer.on("/api/logs/delete", HTTP_POST, []() {
    if (!fsReady || !LittleFS.exists("/telegraph_log.csv")) {
      webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"ยังไม่มีไฟล์ประวัติ\"}");
      return;
    }
    int targetRow = webServer.arg("row").toInt();
    if (targetRow < 0) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"หมายเลขรายการไม่ถูกต้อง\"}");
      return;
    }
    File src = LittleFS.open("/telegraph_log.csv", "r");
    File dst = LittleFS.open("/telegraph_log.tmp", "w");
    if (!src || !dst) {
      if (src) src.close();
      if (dst) dst.close();
      webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"ไม่สามารถเปิดไฟล์ประวัติได้\"}");
      return;
    }
    bool deleted = false;
    int lineIdx = 0; // 0 = header, 1+ = data rows (row = lineIdx - 1)
    while (src.available()) {
      String line = src.readStringUntil('\n');
      line.replace("\r", "");
      if (lineIdx == 0) {
        dst.println(line);
      } else if ((lineIdx - 1) == targetRow) {
        deleted = true;
      } else if (line.length() > 0) {
        dst.println(line);
      }
      lineIdx++;
    }
    src.close();
    dst.close();
    if (!deleted) {
      LittleFS.remove("/telegraph_log.tmp");
      webServer.send(404, "application/json", "{\"ok\":false,\"error\":\"ไม่พบรายการที่ต้องการลบ\"}");
      return;
    }
    LittleFS.remove("/telegraph_log.csv");
    LittleFS.rename("/telegraph_log.tmp", "/telegraph_log.csv");
    webServer.send(200, "application/json", "{\"ok\":true}");
  });

  webServer.on("/api/logs/clear", HTTP_POST, []() {
    if (fsReady && LittleFS.exists("/telegraph_log.csv")) {
      LittleFS.remove("/telegraph_log.csv");
    }
    if (webServer.arg("resetSeq") == "1") {
      resetSlipSeqNVS();
    }
    webServer.send(200, "application/json", "{\"ok\":true}");
  });

  webServer.on("/api/logs/reset_seq", HTTP_POST, []() {
    resetSlipSeqNVS();
    webServer.send(200, "application/json", "{\"ok\":true}");
  });

  // หน้าแสดงและดาวน์โหลดใบโทรเลข PNG (เสิร์ฟตรงจาก ESP32 ไม่ติด 404!)
  webServer.on("/slip", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/slip.html")) {
      File f = LittleFS.open("/slip.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "slip.html not found");
    }
  });
  webServer.on("/pspimpdeedIISM.ttf", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/pspimpdeedIISM.ttf")) {
      File f = LittleFS.open("/pspimpdeedIISM.ttf", "r");
      webServer.streamFile(f, "font/ttf");
      f.close();
    } else webServer.send(404, "text/plain", "font not found");
  });
  webServer.on("/SOV_300.ttf", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/SOV_300.ttf")) {
      File f = LittleFS.open("/SOV_300.ttf", "r");
      webServer.streamFile(f, "font/ttf");
      f.close();
    } else webServer.send(404, "text/plain", "font not found");
  });
  webServer.on("/qrcode.min.js", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/qrcode.min.js")) {
      File f = LittleFS.open("/qrcode.min.js", "r");
      webServer.streamFile(f, "application/javascript; charset=utf-8");
      f.close();
    } else webServer.send(404, "text/plain", "qrcode.min.js not found");
  });

  // รับการเคาะรหัสมอร์สจากปุ่มสำรองบนมือถือ (ส่งเสียงออกลำโพง ESP32 จริงด้วย!)
  webServer.on("/api/key", HTTP_POST, []() {
    recordActivity();
    if (webServer.arg("state") == "down") {
      if (currentScreen == SCREEN_KEYING) {
        // เล่นเสียงสดบนลำโพง ESP32 ระหว่างกดค้าง (ตั้งตัดอัตโนมัติ 1.5s กันค้างหากเน็ตหลุด)
        playTimedTone(TONE_FREQ_HZ, 1500);
      }
      webServer.send(200, "application/json", "{\"ok\":true}");
      return;
    }
    unsigned long ms = (unsigned long)webServer.arg("ms").toInt();
    if (ms < 20) ms = 80;
    stopMorseTone();
    webServer.send(200, "application/json", "{\"ok\":true}");
    handleMorseKeyRelease(ms);
  });

  // ปรับระดับเสียงลำโพงบอร์ด ESP32 (0-100%, บันทึกถาวรใน NVS)
  webServer.on("/api/volume", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.send(200, "application/json", "{\"vol\":" + String(speakerVolume) + "}");
  });

  webServer.on("/api/volume", HTTP_POST, []() {
    if (webServer.hasArg("vol")) {
      int v = webServer.arg("vol").toInt();
      applySpeakerVolume(v, true);
    }
    if (webServer.arg("test") == "1") {
      playTestBeep();
    }
    webServer.send(200, "application/json", "{\"ok\":true,\"vol\":" + String(speakerVolume) + "}");
  });

  // เปิด/ปิดเสียงติ๊ดๆ ของแอนิเมชันพักจอ (Attract Mode, บันทึกถาวรใน NVS)
  webServer.on("/api/attract_sound", HTTP_POST, []() {
    bool on = (webServer.arg("on") == "1");
    setAttractSound(on, true);
    if (on) playTestBeep();
    webServer.send(200, "application/json",
                   "{\"ok\":true,\"attractSound\":" + String(attractSoundEnabled ? "true" : "false") + "}");
  });

  // หน้า Live Telegraph Wall สำหรับจอทีวี / โปรเจกเตอร์ในงานนิทรรศการ
  webServer.on("/wall", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/wall.html")) {
      File f = LittleFS.open("/wall.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "wall.html not found");
    }
  });

  // ---------------- WEB OTA (ล็อกด้วย PIN: firmware.bin, littlefs.bin, และไฟล์เดี่ยว) ----------------
  webServer.on("/update", HTTP_GET, []() {
    if (fsReady && LittleFS.exists("/update.html")) {
      File f = LittleFS.open("/update.html", "r");
      webServer.streamFile(f, "text/html; charset=utf-8");
      f.close();
    } else {
      webServer.send(404, "text/plain", "update.html not found");
    }
  });

  webServer.on("/api/ota/info", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    if (!checkOtaPin()) {
      webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
      return;
    }
    String filesJson = "[";
    if (fsReady) {
      File root = LittleFS.open("/");
      if (root) {
        File entry = root.openNextFile();
        int cnt = 0;
        while (entry) {
          if (!entry.isDirectory()) {
            String nm = String(entry.name());
            nm.replace("\"", "\\\"");
            if (cnt > 0) filesJson += ",";
            filesJson += "{\"name\":\"" + nm + "\",\"size\":" + String((unsigned long)entry.size()) + "}";
            cnt++;
          }
          entry = root.openNextFile();
        }
        root.close();
      }
    }
    filesJson += "]";
    String json = "{\"ok\":true,\"version\":\"" + String(FW_VERSION) + "\"" +
                  ",\"wifiConnected\":" + String(wifiConnected ? "true" : "false") +
                  ",\"sketchSize\":" + String((unsigned long)ESP.getSketchSize()) +
                  ",\"freeSketch\":" + String((unsigned long)ESP.getFreeSketchSpace()) +
                  ",\"fsTotal\":" + String((unsigned long)(fsReady ? LittleFS.totalBytes() : 0)) +
                  ",\"fsUsed\":" + String((unsigned long)(fsReady ? LittleFS.usedBytes() : 0)) +
                  ",\"files\":" + filesJson + "}";
    webServer.send(200, "application/json", json);
  });

  // 0) เช็กเวอร์ชันล่าสุดจาก GitHub (ota/version.json)
  webServer.on("/api/ota/github/check", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    if (!checkOtaPin()) {
      webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
      return;
    }
    if (!wifiConnected) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"บอร์ดยังไม่ได้ต่อ Wi-Fi ที่มีอินเทอร์เน็ต\"}");
      return;
    }
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(10000);
    String url = String(GITHUB_RAW_BASE) + "/ota/version.json";
    if (!http.begin(client, url)) {
      webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"เชื่อมต่อ GitHub ไม่ได้\"}");
      return;
    }
    int code = http.GET();
    String body = (code == HTTP_CODE_OK) ? http.getString() : "";
    http.end();
    if (code != HTTP_CODE_OK || body.length() < 2) {
      webServer.send(502, "application/json", "{\"ok\":false,\"error\":\"ดึงข้อมูลเวอร์ชันจาก GitHub ไม่สำเร็จ (HTTP " + String(code) + ")\"}");
      return;
    }
    webServer.send(200, "application/json", "{\"ok\":true,\"current\":\"" + String(FW_VERSION) + "\",\"remote\":" + body + "}");
  });

  // 0.5) อัปเดตจาก GitHub อัตโนมัติ (mode=web อัปเดตไฟล์หน้าเว็บทั้งหมด, mode=firmware อัปเดต .bin)
  webServer.on("/api/ota/github", HTTP_POST, []() {
    if (!checkOtaPin()) {
      webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
      return;
    }
    if (!wifiConnected) {
      webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"บอร์ดยังไม่ได้ต่อ Wi-Fi ที่มีอินเทอร์เน็ต\"}");
      return;
    }
    String mode = webServer.arg("mode");
    if (mode == "web") {
      if (!fsReady) {
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"LittleFS not ready\"}");
        return;
      }
      static const char* WEB_FILES[] = {
        "remote.html", "logs.html", "wall.html", "slip.html",
        "officers.html", "wifi.html", "update.html", "qrcode.min.js"
      };
      int updated = 0;
      size_t totalBytes = 0;
      String err;
      for (const char* fn : WEB_FILES) {
        String url = String(GITHUB_RAW_BASE) + "/data/" + String(fn);
        size_t sz = 0;
        if (!downloadUrlToLittleFS(url, "/" + String(fn), sz, err)) {
          err.replace("\"", "\\\"");
          webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
          return;
        }
        updated++;
        totalBytes += sz;
      }
      webServer.send(200, "application/json",
                     "{\"ok\":true,\"updated\":" + String(updated) +
                     ",\"bytes\":" + String((unsigned long)totalBytes) + "}");
      return;
    }

    if (mode == "firmware") {
      String fwUrl = String(GITHUB_RAW_BASE) + "/ota/cyd_ili9341.bin";
      String err;
      if (!performGithubFirmwareOta(fwUrl, err)) {
        err.replace("\"", "\\\"");
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
        return;
      }
      webServer.send(200, "application/json", "{\"ok\":true,\"reboot\":true}");
      delay(500);
      ESP.restart();
      return;
    }

    webServer.send(400, "application/json", "{\"ok\":false,\"error\":\"โหมดไม่ถูกต้อง (ใช้ web หรือ firmware)\"}");
  });

  // 1) อัปเดตเฟิร์มแวร์ firmware.bin (สล็อต OTA อัตโนมัติ)
  webServer.on("/api/ota/firmware", HTTP_POST,
    []() {
      bool ok = (otaPinOk && otaUploadOk && !Update.hasError());
      if (!otaPinOk) {
        webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
        return;
      }
      if (ok) {
        webServer.send(200, "application/json", "{\"ok\":true,\"reboot\":true}");
        delay(500);
        ESP.restart();
      } else {
        resumeAudioAfterOta();
        String msg = otaErrorMsg.length() ? otaErrorMsg : String(Update.errorString());
        msg.replace("\"", "\\\"");
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + msg + "\"}");
      }
    },
    []() {
      HTTPUpload& up = webServer.upload();
      if (up.status == UPLOAD_FILE_START) {
        otaPinOk = checkOtaPin();
        otaUploadOk = false;
        otaErrorMsg = "";
        if (!otaPinOk) return;
        pauseAudioForOta();
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
          otaErrorMsg = Update.errorString();
        } else {
          otaUploadOk = true;
        }
      } else if (up.status == UPLOAD_FILE_WRITE && otaPinOk && otaUploadOk) {
        if (Update.write(up.buf, up.currentSize) != up.currentSize) {
          otaUploadOk = false;
          otaErrorMsg = Update.errorString();
        }
      } else if (up.status == UPLOAD_FILE_END && otaPinOk && otaUploadOk) {
        if (!Update.end(true)) {
          otaUploadOk = false;
          otaErrorMsg = Update.errorString();
        }
      } else if (up.status == UPLOAD_FILE_ABORTED && otaPinOk) {
        Update.abort();
        otaUploadOk = false;
        otaErrorMsg = "Upload aborted";
        resumeAudioAfterOta();
      }
    }
  );

  // 2) อัปเดต LittleFS ทั้งก้อน (littlefs.bin)
  webServer.on("/api/ota/fs", HTTP_POST,
    []() {
      bool ok = (otaPinOk && otaUploadOk && !Update.hasError());
      if (!otaPinOk) {
        webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
        return;
      }
      if (ok) {
        webServer.send(200, "application/json", "{\"ok\":true,\"reboot\":true}");
        delay(500);
        ESP.restart();
      } else {
        fsReady = LittleFS.begin(true);
        resumeAudioAfterOta();
        String msg = otaErrorMsg.length() ? otaErrorMsg : String(Update.errorString());
        msg.replace("\"", "\\\"");
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + msg + "\"}");
      }
    },
    []() {
      HTTPUpload& up = webServer.upload();
      if (up.status == UPLOAD_FILE_START) {
        otaPinOk = checkOtaPin();
        otaUploadOk = false;
        otaErrorMsg = "";
        if (!otaPinOk) return;
        pauseAudioForOta();
        if (fsReady) { LittleFS.end(); fsReady = false; }
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_SPIFFS)) {
          otaErrorMsg = Update.errorString();
        } else {
          otaUploadOk = true;
        }
      } else if (up.status == UPLOAD_FILE_WRITE && otaPinOk && otaUploadOk) {
        if (Update.write(up.buf, up.currentSize) != up.currentSize) {
          otaUploadOk = false;
          otaErrorMsg = Update.errorString();
        }
      } else if (up.status == UPLOAD_FILE_END && otaPinOk && otaUploadOk) {
        if (!Update.end(true)) {
          otaUploadOk = false;
          otaErrorMsg = Update.errorString();
        }
      } else if (up.status == UPLOAD_FILE_ABORTED && otaPinOk) {
        Update.abort();
        otaUploadOk = false;
        otaErrorMsg = "Upload aborted";
        fsReady = LittleFS.begin(true);
        resumeAudioAfterOta();
      }
    }
  );

  // 3) อัปเดตไฟล์หน้าเว็บ/ฟอนต์รายไฟล์ใน LittleFS (ไม่ลบ /telegraph_log.csv!)
  webServer.on("/api/ota/file", HTTP_POST,
    []() {
      if (!otaPinOk) {
        webServer.send(403, "application/json", "{\"ok\":false,\"error\":\"รหัส PIN ไม่ถูกต้อง\"}");
        return;
      }
      if (otaUploadOk) {
        String p = otaSinglePath; p.replace("\"", "\\\"");
        webServer.send(200, "application/json",
                       "{\"ok\":true,\"path\":\"" + p + "\",\"bytes\":" + String((unsigned long)otaSingleBytes) + "}");
      } else {
        String msg = otaErrorMsg.length() ? otaErrorMsg : String("บันทึกไฟล์ไม่สำเร็จ");
        msg.replace("\"", "\\\"");
        webServer.send(500, "application/json", "{\"ok\":false,\"error\":\"" + msg + "\"}");
      }
    },
    []() {
      HTTPUpload& up = webServer.upload();
      if (up.status == UPLOAD_FILE_START) {
        otaPinOk = checkOtaPin();
        otaUploadOk = false;
        otaErrorMsg = "";
        otaSingleBytes = 0;
        otaSinglePath = "";
        if (!otaPinOk) return;
        if (!fsReady) { otaErrorMsg = "LittleFS not ready"; return; }
        String fname = up.filename;
        int sl = fname.lastIndexOf('/');
        if (sl >= 0) fname = fname.substring(sl + 1);
        int bsl = fname.lastIndexOf('\\');
        if (bsl >= 0) fname = fname.substring(bsl + 1);
        fname.trim();
        if (fname.length() == 0 || fname.indexOf("..") >= 0) {
          otaErrorMsg = "ชื่อไฟล์ไม่ถูกต้อง";
          return;
        }
        otaSinglePath = "/" + fname;
        otaSingleFile = LittleFS.open(otaSinglePath, "w");
        if (!otaSingleFile) {
          otaErrorMsg = "เปิดไฟล์สำหรับเขียนไม่ได้";
          return;
        }
        otaUploadOk = true;
      } else if (up.status == UPLOAD_FILE_WRITE && otaPinOk && otaUploadOk) {
        if (otaSingleFile) {
          size_t w = otaSingleFile.write(up.buf, up.currentSize);
          otaSingleBytes += w;
          if (w != up.currentSize) {
            otaUploadOk = false;
            otaErrorMsg = "พื้นที่ LittleFS อาจเต็ม";
          }
        }
      } else if (up.status == UPLOAD_FILE_END && otaPinOk) {
        if (otaSingleFile) otaSingleFile.close();
      } else if (up.status == UPLOAD_FILE_ABORTED && otaPinOk) {
        if (otaSingleFile) otaSingleFile.close();
        otaUploadOk = false;
        otaErrorMsg = "Upload aborted";
      }
    }
  );

  webServer.on("/api/status", HTTP_GET, []() {
    auto jEsc = [](String s) {
      s.replace("\\", "\\\\");
      s.replace("\"", "\\\"");
      s.replace("\r", "");
      s.replace("\n", " ");
      return s;
    };
    bool hasSlip = (currentScreen == SCREEN_SLIP || currentScreen == SCREEN_QR);
    bool busy = isBoardBusy();
    String kGlyph = (currentScreen == SCREEN_KEYING && curStepIdx < stepCount) ? steps[curStepIdx].glyph : "";
    String kCode  = (currentScreen == SCREEN_KEYING && curStepIdx < stepCount) ? steps[curStepIdx].code  : "";
    String json = "{\"screen\":" + String((int)currentScreen) +
                  ",\"busy\":" + String(busy ? "true" : "false") +
                  ",\"hasSlip\":" + String(hasSlip ? "true" : "false") +
                  ",\"kStep\":" + String(curStepIdx) +
                  ",\"kTotal\":" + String(stepCount) +
                  ",\"kSym\":" + String(curSymIdx) +
                  ",\"kGlyph\":\"" + jEsc(kGlyph) + "\"" +
                  ",\"kCode\":\"" + jEsc(kCode) + "\"" +
                  ",\"replayId\":" + String(replayCounter) +
                  ",\"vol\":" + String(speakerVolume) +
                  ",\"attractSound\":" + String(attractSoundEnabled ? "true" : "false") +
                  ",\"lang\":\"" + currentLang + "\"" +
                  ",\"morse\":\"" + jEsc(currentMorseRaw) + "\"" +
                  ",\"qrUrl\":\"" + jEsc(lastSlip.qrUrl) + "\"" +
                  ",\"slipSeq\":" + String(lastSlip.seqNum) +
                  ",\"slipEpoch\":" + String((unsigned long)lastSlip.epoch) +
                  ",\"slipSerial\":\"" + jEsc(lastSlip.serialThai) + "\"" +
                  ",\"slipSender\":\"" + jEsc(lastSlip.sender) + "\"" +
                  ",\"slipReceiver\":\"" + jEsc(lastSlip.receiver) + "\"" +
                  ",\"slipMessage\":\"" + jEsc(lastSlip.message) + "\"" +
                  ",\"slipOfficer\":\"" + jEsc(lastSlip.officerName) + "\"" +
                  ",\"slipDate\":\"" + jEsc(lastSlip.dateStr) + "\"" +
                  ",\"slipTime\":\"" + jEsc(lastSlip.fullTime) + "\"" +
                  ",\"slipLang\":\"" + jEsc(lastSlip.lang.length() ? lastSlip.lang : String("th")) + "\"}";
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.send(200, "application/json", json);
  });

  webServer.begin();
  Serial.println("[HTTP] Web Remote server started on port 80");
}

// ============================================================================
// SETUP & LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(200);

  pinMode(PIN_MORSE_KEY, INPUT_PULLUP);
  initSpeakerDAC();

  tft.init();
  tft.setRotation(1);

  // ต้องตั้งค่า PWM Backlight GPIO 21 หลัง tft.init() เพราะ TFT_eSPI::init() จะรีเซ็ตขา TFT_BL กลับเป็น digitalWrite
  ledcAttach(TFT_BL_PIN, 5000, 8);
  setBacklightBrightness(BL_BRIGHT_FULL);

  SPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
  pinMode(XPT2046_CS, OUTPUT);
  digitalWrite(XPT2046_CS, HIGH);
  pinMode(XPT2046_IRQ, INPUT);

  // เปิดใช้งาน PENIRQ บนชิป XPT2046 ตั้งแต่เปิดเครื่อง (ส่ง 0xD0)
  SPI.beginTransaction(SPISettings(1500000, MSBFIRST, SPI_MODE0));
  digitalWrite(XPT2046_CS, LOW);
  xptRead12(0xD0);
  digitalWrite(XPT2046_CS, HIGH);
  SPI.endTransaction();
  delay(20);

  fsReady = LittleFS.begin(true);
  if (fsReady) {
    hasUi16   = LittleFS.exists("/ui16.vlw");
    hasUi22   = LittleFS.exists("/ui22.vlw");
    hasUi28   = LittleFS.exists("/ui28.vlw");
    hasThai14 = LittleFS.exists("/thai14.vlw");
    hasThai24 = LittleFS.exists("/thai24.vlw");
    hasSign28 = LittleFS.exists("/sign28.vlw");
  }

  loadOfficerConfig();
  loadTouchCal();
  // หากยังไม่เคยคาลิเบรต (หรือกดหน้าจอค้างไว้ตอนเปิดเครื่อง) ให้เข้าหน้าคาลิเบรต 3 จุด
  int16_t rx, ry, rz;
  if (!tcal.valid || readRawTouch(rx, ry, rz)) {
    runTouchCalibration();
  }

  connectWiFiAndNTP();
  setupWebRemote();
  lastActivityMs = millis();
  currentScreen = SCREEN_MENU;
  drawMenuScreen();
}

void checkIdleTimers() {
  unsigned long idle = millis() - lastActivityMs;

  // 1. โหมด Attract Mode: เมื่ออยู่หน้าเมนูหรือหน้าฟอร์มว่างเกิน 45 วินาที ให้โชว์แอนิเมชันเรียกผู้เข้าชมแบบเงียบ
  bool hasDraft = fields[0].length() || fields[1].length() || fields[2].length();
  if (!isScreenDimmed && idle > IDLE_ATTRACT_MS &&
      (currentScreen == SCREEN_MENU || (currentScreen == SCREEN_FORM && !hasDraft))) {
    currentScreen = SCREEN_ATTRACT;
    drawAttractScreen();
    Serial.println("[IDLE] Entering Attract Mode");
  }

  // 2. รีเซ็ตกลับหน้าแรกอัตโนมัติเมื่อไม่มีการใช้งานเกิน 2 นาที (ป้องกันค้างหน้าเคาะ/QR/พิมพ์ค้าง)
  if (!idleResetDone && idle > IDLE_RESET_MS) {
    idleResetDone = true;
    if (currentScreen == SCREEN_KEYING || currentScreen == SCREEN_SLIP ||
        currentScreen == SCREEN_QR || (currentScreen == SCREEN_FORM && hasDraft)) {
      stopMorseTone();
      touchKeyHolding = false;
      fields[FIELD_SENDER] = "";
      fields[FIELD_RECEIVER] = "";
      fields[FIELD_MESSAGE] = "";
      stepCount = 0;
      currentScreen = SCREEN_ATTRACT;
      drawAttractScreen();
      Serial.println("[IDLE] Auto-reset to Attract Mode after 2 min");
    }
  }

  // 3. โหมดถนอมจอ: หรี่ไฟ Backlight เหลือ 10% เมื่อไม่มีการใช้งานเกิน 3 นาที
  if (!isScreenDimmed && idle > IDLE_DIM_MS) {
    isScreenDimmed = true;
    setBacklightBrightness(BL_BRIGHT_DIM);
    Serial.println("[IDLE] Screen dimmed to 10% after 3 min");
  }
}

void loop() {
  webServer.handleClient();
  handleSerialCommands();
  checkIdleTimers();
  updateAttractAnimation();

  // 1. ปุ่มหัวเห็ด EB2F-11M
  int raw = digitalRead(PIN_MORSE_KEY);
  if (raw != lastRawReading) {
    lastDebounceTime = millis();
    lastRawReading = raw;
  }
  if ((millis() - lastDebounceTime) > DEBOUNCE_MS) {
    if (raw == LOW && !keyPressed) {
      bool wasDim = isScreenDimmed;
      recordActivity();
      keyPressed = true;
      keyPressStart = millis();
      if (!wasDim && currentScreen == SCREEN_KEYING) startMorseTone();
    } else if (raw == HIGH && keyPressed) {
      recordActivity();
      keyPressed = false;
      stopMorseTone();
      handleMorseKeyRelease(millis() - keyPressStart);
    }
  }

  // 2. ทัชสกรีน XPT2046 (หลังคาลิเบรต 3 จุด)
  int tx, ty;
  bool touching = readTouchXY(tx, ty);

  if (currentScreen == SCREEN_KEYING && touchKeyHolding) {
    if (!touching) {
      recordActivity();
      touchKeyHolding = false;
      wasTouching = false;
      stopMorseTone();
      handleMorseKeyRelease(millis() - touchKeyStartMs);
      lastTouchMs = millis();
    }
    return;
  }

  if (!touching) {
    wasTouching = false;
    return;
  }

  if (!wasTouching && (millis() - lastTouchMs) > 120) {
    bool wasDim = isScreenDimmed;
    recordActivity();
    wasTouching = true;
    lastTouchMs = millis();
    if (wasDim) return; // แตะครั้งแรกตอนจอหรี่ ให้แค่ปลุกจอสว่าง 100% โดยไม่เผลอกดปุ่ม

    if (currentScreen == SCREEN_ATTRACT) {
      currentScreen = SCREEN_FORM;
      drawFormScreen();
    } else if (currentScreen == SCREEN_MENU) {
      handleMenuTouch(tx, ty);
    } else if (currentScreen == SCREEN_WIFI) {
      handleWifiTouch(tx, ty);
    } else if (currentScreen == SCREEN_FORM) {
      handleFormTouch(tx, ty);
    } else if (currentScreen == SCREEN_KEYING) {
      if (ty >= 198) {
        if (tx < 104) {
          currentScreen = SCREEN_FORM;
          drawFormScreen();
        } else if (tx < 216) {
          touchKeyHolding = true;
          touchKeyStartMs = millis();
          startMorseTone();
        } else {
          currentScreen = SCREEN_SLIP;
          drawSlipScreen(true, true);
        }
      }
    } else if (currentScreen == SCREEN_SLIP) {
      handleSlipTouch(tx, ty);
    } else if (currentScreen == SCREEN_QR) {
      currentScreen = SCREEN_SLIP;
      drawSlipScreen(false, false);
    }
  }
}
