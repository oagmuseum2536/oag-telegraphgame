#pragma once
#include <Arduino.h>

// ============================================================================
// ระบบปฏิทิน ร.ศ. (รัตนโกสินทร์ศก), ปีนักษัตร และเวลาไทยโบราณ (ย่ำรุ่ง/โมง/ทุ่ม/ยาม)
// สำหรับ ESP32 CYD (UTF-8)
// ============================================================================

struct ThaiEraTime {
  int rsYear;
  String rsText;       // เช่น "ร.ศ. ๒๔๕"
  String zodiacText;   // เช่น "ปีมะเมีย"
  String dateStr;      // เช่น "๒๙ พ.ย. ร.ศ. ๒๔๕ ปีมะเมีย"
  String shortTime;    // เช่น "ยาม ๒" หรือ "บ่าย ๓ โมง"
  String fullTime;     // เช่น "ยาม ๒ (๔ ทุ่ม ๑๕ นาที)"
};

inline String toThaiNum(const String& s) {
  static const char* THAI_DIGITS[10] = {
    "๐", "๑", "๒", "๓", "๔", "๕", "๖", "๗", "๘", "๙"
  };
  String out = "";
  out.reserve(s.length() * 3);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c >= '0' && c <= '9') out += THAI_DIGITS[c - '0'];
    else out += c;
  }
  return out;
}

inline String formatSlipSerialThai(int seqNum, int rsYear) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d/%04d", seqNum, rsYear);
  return "เลขที่ " + toThaiNum(String(buf));
}

inline const char* getThaiZodiac(int adYear) {
  static const char* ZODIAC[12] = {
    "ชวด", "ฉลู", "ขาล", "เถาะ", "มะโรง", "มะเส็ง",
    "มะเมีย", "มะแม", "วอก", "ระกา", "จอ", "กุน"
  };
  int idx = ((adYear - 4) % 12 + 12) % 12;
  return ZODIAC[idx];
}

inline const char* getThaiMonthShort(int month1to12) {
  static const char* MONTHS[12] = {
    "ม.ค.", "ก.พ.", "มี.ค.", "เม.ย.", "พ.ค.", "มิ.ย.",
    "ก.ค.", "ส.ค.", "ก.ย.", "ต.ค.", "พ.ย.", "ธ.ค."
  };
  if (month1to12 < 1 || month1to12 > 12) return "";
  return MONTHS[month1to12 - 1];
}

// คำนวณ ร.ศ. และเวลาไทยโบราณจาก ค.ศ., เดือน (1-12), วัน, ชั่วโมง (0-23), นาที (0-59)
inline ThaiEraTime formatThaiEraTime(int adYear, int month, int day, int hour, int minute) {
  ThaiEraTime out;
  out.rsYear = adYear - 1781; // ร.ศ. 1 = ค.ศ. 1782 (พ.ศ. 2325)
  out.rsText = "ร.ศ. " + String(out.rsYear);
  out.zodiacText = String("ปี") + getThaiZodiac(adYear);
  out.dateStr = String(day) + " " + getThaiMonthShort(month) + " " + out.rsText + " " + out.zodiacText;

  String minText = (minute == 0) ? "" : (" " + String(minute) + " นาที");
  String timeText = "";
  String yamText = "";

  if (hour == 6 && minute == 0) {
    timeText = "ย่ำรุ่ง";
  } else if (hour >= 6 && hour <= 11) {
    timeText = (hour == 6 ? String("ย่ำรุ่ง") : (String(hour - 6) + " โมงเช้า")) + minText;
  } else if (hour == 12) {
    timeText = "เที่ยงวัน" + minText;
  } else if (hour >= 13 && hour <= 17) {
    timeText = "บ่าย " + String(hour - 12) + " โมง" + minText;
  } else if (hour == 18) {
    timeText = "ย่ำค่ำ" + minText;
    yamText = "ยาม 1";
  } else if (hour >= 19 && hour <= 20) {
    timeText = String(hour - 18) + " ทุ่ม" + minText;
    yamText = "ยาม 1";
  } else if (hour >= 21 && hour <= 23) {
    timeText = String(hour - 18) + " ทุ่ม" + minText;
    yamText = "ยาม 2";
  } else if (hour == 0 && minute == 0) {
    timeText = "เที่ยงคืน";
    yamText = "สองยาม";
  } else if (hour >= 0 && hour <= 2) {
    timeText = (hour == 0 ? String("เที่ยงคืน") : ("ตี " + String(hour))) + minText;
    yamText = "ยาม 3";
  } else { // 03:00 - 05:59
    timeText = "ตี " + String(hour) + minText;
    yamText = (hour == 3 && minute == 0) ? "สามยาม" : "ยาม 4";
  }

  out.shortTime = yamText.length() > 0 ? yamText : timeText;
  out.fullTime = yamText.length() > 0 ? (yamText + " (" + timeText + ")") : timeText;
  return out;
}
