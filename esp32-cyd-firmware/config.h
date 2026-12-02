#pragma once

// ============================================================================
// การตั้งค่าหลักสำหรับ ESP32 CYD (ESP32-2432S028R) — รูปแบบ A (Wi-Fi + QR URL)
// หมายเหตุ: สามารถสร้างไฟล์ config.local.h (อยู่ใน .gitignore) เพื่อใส่รหัส Wi-Fi จริง
//           โดยไม่ต้องกลัวหลุดขึ้น Git
// ============================================================================

#if __has_include("config.local.h")
  #include "config.local.h"
#endif

// ---------------- 1. WI-FI & NTP (เวลาจริงประเทศไทย GMT+7) ----------------
#ifndef WIFI_SSID
  #define WIFI_SSID        "YOUR_MUSEUM_WIFI"
#endif

#ifndef WIFI_PASSWORD
  #define WIFI_PASSWORD    "YOUR_WIFI_PASSWORD"
#endif

// หากยังไม่ตั้งค่า Wi-Fi พิพิธภัณฑ์ บอร์ดจะปล่อย Wi-Fi ชื่อนี้ให้มือถือ/แท็บเล็ตเกาะพิมพ์ได้ทันที
#ifndef AP_SSID
  #define AP_SSID          "OAG-Telegraph"
#endif
#ifndef AP_PASSWORD
  #define AP_PASSWORD      ""   // ว่าง = เปิดโล่ง เชื่อมต่อแตะเดียว
#endif

#define WIFI_CONNECT_TIMEOUT_MS  10000
#define NTP_SERVER_1             "pool.ntp.org"
#define NTP_SERVER_2             "time.nist.gov"
#define GMT_OFFSET_SEC           (7 * 3600) // เวลาไทย UTC+7
#define DAYLIGHT_OFFSET_SEC      0

// ---------------- 2. URL สำหรับ QR CODE และ GITHUB OTA ----------------
// ชี้ไปยัง GitHub Pages ที่มีไฟล์ web-simulator-320x240/index.html + ฟอนต์
#ifndef QR_BASE_URL
  #define QR_BASE_URL      "https://oagmuseum2536.github.io/oag-telegraphgame/web-simulator-320x240/"
#endif
#ifndef FW_VERSION
  #define FW_VERSION       "2026.12.02-attract1"
#endif
#ifndef GITHUB_RAW_BASE
  #define GITHUB_RAW_BASE  "https://raw.githubusercontent.com/oagmuseum2536/oag-telegraphgame/main/esp32-cyd-firmware"
#endif

// ---------------- 3. BACKUP WEBHOOK (ไม่บังคับ) ----------------
// หากต้องการส่งสำรองข้อมูลขึ้น Google Sheets / Server อัตโนมัติ ให้ใส่ URL ที่นี่
#ifndef BACKUP_WEBHOOK_URL
  #define BACKUP_WEBHOOK_URL ""
#endif

// ---------------- 4. PIN DEFINITIONS (ESP32-2432S028R CYD) ----------------
#define TFT_BL_PIN         21   // Backlight
#define XPT2046_IRQ        36
#define XPT2046_MOSI       32
#define XPT2046_MISO       39
#define XPT2046_CLK        25
#define XPT2046_CS         33

#define SD_CS_PIN          5    // ช่องเสียบ MicroSD บนบอร์ด CYD (VSPI default)
#define PIN_MORSE_KEY      22   // ปุ่มหัวเห็ด EB2F-11M (NO+COM -> GPIO 22 + GND)
#define PIN_SPEAKER        26   // ช่องลำโพงบนบอร์ด CYD (แอมป์ SC8002B -> ลำโพง 8Ω 2W)

// ---------------- 5. TOUCHSCREEN CALIBRATION (ปรับจูนเมื่อบอร์ดมาถึง) ----------------
#define TOUCH_RAW_MIN_X    240
#define TOUCH_RAW_MAX_X    3820
#define TOUCH_RAW_MIN_Y    260
#define TOUCH_RAW_MAX_Y    3850

// ---------------- 6. TIMING & AUDIO ----------------
#define DEBOUNCE_MS        25
#define DOT_DASH_MS        210  // กดสั้น < 210ms = จุด (.), กดค้าง >= 210ms = ขีด (-)
#define TONE_FREQ_HZ       700  // ความถี่มาตรฐาน CW Radio Telegraph (600-750Hz, นิยม 700Hz)
#define DEFAULT_SPEAKER_VOL 60  // ระดับเสียงลำโพงเริ่มต้น 0-100% (ปรับเพิ่ม/ลดได้จากรีโมท)
#define MORSE_UNIT_MS      80   // จังหวะมาตรฐาน ITU 1:3:1:3 (~15 WPM: จุด 80ms, ขีด 240ms)
#define MAX_FIELD_CHARS    18   // จำกัดความยาวอักขระแต่ละช่อง (ตรงกับตัวจำลอง)
