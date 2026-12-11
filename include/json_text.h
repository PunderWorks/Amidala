// json_text.h
// Appends text to a JSON document as a quoted, escaped string. For text the
// board doesn't control (an uploaded file, release notes): quotes,
// backslashes and control characters can't break the JSON. Pure; relies on
// String already being visible (Arduino's, or arduino_mock.h's in tests).
#pragma once

#include <stdio.h>

namespace json_text {

inline void appendString(String &json, const char *s) {
  json += '"';
  char buf[8];
  for (const char *p = s ? s : ""; *p; p++) {
    unsigned char ch = (unsigned char)*p;
    if (ch == '"' || ch == '\\') {
      json += '\\';
      json += (char)ch;
    } else if (ch == '\n') {
      json += "\\n";
    } else if (ch < 0x20 || ch == 0x7f) {
      snprintf(buf, sizeof(buf), "\\u%04x", ch);
      json += buf;
    } else {
      json += (char)ch;
    }
  }
  json += '"';
}

}  // namespace json_text
