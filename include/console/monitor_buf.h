// monitor_buf.h
// Circular ring buffer for the serial monitor log.
// Extracted so it can be unit-tested without pulling in WiFi/WebServer.
//
// Usage: define MONITOR_BUF_OWNER in exactly one translation unit before
// including this header to get the storage definitions; all other TUs that
// need read access get the extern declarations.

#pragma once

#include <stdint.h>
#include "core/json_text.h"
#include <string.h>

#define MON_LINES    256
#define MON_LINE_LEN 96

struct MonLine {
    char text[MON_LINE_LEN];
    char cls; // 't'=tx  'r'=rx  'i'=info
};

// Optional sink invoked with every appended line, in addition to the ring
// buffer itself -- lets higher-level code (see debug_file_logger.h) persist
// monitor output to SD without this header taking on that dependency: it's
// deliberately kept free of anything beyond stdint/string.h (see header
// comment above) so it stays usable from a plain native unit test. A bare
// function pointer, not a callback registry -- there's only ever one
// consumer (the runtime debug-mode SD logger, issue #199).
typedef void (*MonAppendSink)(const char* text, char cls);

#ifdef MONITOR_BUF_OWNER
// sMonBuf is ~24.8KB (MON_LINES * sizeof(MonLine)) -- as a static array it
// would sit in internal SRAM for the life of the process. Heap-allocate it
// from PSRAM instead on real hardware (issue #172); native unit tests
// (UNIT_TEST, see platformio.ini's env:native) have no PSRAM/ESP-IDF heap
// caps, so they keep a plain static array.
#ifndef UNIT_TEST
#include <esp_heap_caps.h>
inline MonLine* allocMonBufPSRAM() {
    MonLine* buf = static_cast<MonLine*>(
        heap_caps_malloc(sizeof(MonLine) * MON_LINES, MALLOC_CAP_SPIRAM));
    if (!buf) buf = static_cast<MonLine*>(malloc(sizeof(MonLine) * MON_LINES));
    if (buf) memset(buf, 0, sizeof(MonLine) * MON_LINES);
    return buf;
}
MonLine*  sMonBuf   = allocMonBufPSRAM();
#else
static MonLine sMonBufStorage[MON_LINES];
MonLine*  sMonBuf   = sMonBufStorage;
#endif
uint16_t  sMonHead  = 0;
uint16_t  sMonCount = 0;
uint32_t  sMonSeq   = 0;
MonAppendSink sMonAppendSink = nullptr;
#else
extern MonLine*  sMonBuf;
extern uint16_t  sMonHead;
extern uint16_t  sMonCount;
extern uint32_t  sMonSeq;
extern MonAppendSink sMonAppendSink;
#endif

inline void monSetAppendSink(MonAppendSink sink) { sMonAppendSink = sink; }

inline void monAppend(const char* text, char cls = 'i') {
    strncpy(sMonBuf[sMonHead].text, text, MON_LINE_LEN - 1);
    sMonBuf[sMonHead].text[MON_LINE_LEN - 1] = '\0';
    sMonBuf[sMonHead].cls = cls;
    sMonHead = (sMonHead + 1) % MON_LINES;
    if (sMonCount < MON_LINES) sMonCount++;
    sMonSeq++;
    if (sMonAppendSink) sMonAppendSink(text, cls);
}

// Appends `text` to `out` as a JSON string body (between quotes).
// Delegates to json_text::appendEscaped().
template <typename StringT>
inline void monJsonAppendEscaped(StringT& out, const char* text) {
    json_text::appendEscaped(out, text);
}
