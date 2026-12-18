// json_text.h
// Appends text to a JSON document as a quoted, escaped string. For text the
// board doesn't control (an uploaded file, release notes): quotes,
// backslashes and control characters can't break the JSON. Pure; relies on
// String already being visible (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdint.h>

namespace json_text {

template <typename StringT>
inline void appendEscaped(StringT &json, const char *s) {
  static const char *const kHex = "0123456789abcdef";
  for (const char *p = s ? s : ""; *p; p++) {
    uint8_t ch = (uint8_t)*p;
    if (ch == '"' || ch == '\\') {
      json += '\\';
      json += (char)ch;
    } else if (ch == '\n') {
      json += "\\n";
    } else if (ch == '\r') {
      json += "\\r";
    } else if (ch == '\t') {
      json += "\\t";
    } else if (ch < 0x20 || ch == 0x7f) {
      char esc[7] = "\\u0000";
      esc[4] = kHex[(ch >> 4) & 0xF];
      esc[5] = kHex[ch & 0xF];
      json += esc;
    } else {
      json += (char)ch;
    }
  }
}

template <typename StringT>
inline void appendString(StringT &json, const char *s) {
  json += '"';
  appendEscaped(json, s);
  json += '"';
}

}  // namespace json_text
