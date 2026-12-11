// loop_watchdog.h
// Restarts the board if the main loop hangs. The Arduino core arms ESP-IDF's
// task watchdog (with a reset on timeout) but doesn't watch the loop task,
// so a hang in loop() would leave the last motor command running for as long
// as the motor controller obeys it. begin() adds the loop task; the core
// then feeds it once per loop() pass.
//
// Code that blocks inside one pass for a long time (an upload read chunk by
// chunk inside WebServer::handleClient(), an SD scan) calls feed() as it goes.
//
// Firmware only: a thin adapter over esp_task_wdt, with nothing to test natively.
#pragma once

#if !defined(UNIT_TEST)

#include <Arduino.h>
#include <esp_task_wdt.h>

extern bool loopTaskWDTEnabled;  // the Arduino core's main.cpp

namespace loop_watchdog {

// Longer than WebServer's 5 s wait for a stalled upload chunk, so a slow
// client doesn't restart the droid mid-upload.
constexpr uint32_t kTimeoutMs = 8000;

// Call at the end of setup(), once the slow start-up work is done.
inline void begin() {
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = kTimeoutMs;
  cfg.idle_core_mask = 1u << 0;  // the core's default: core 0's idle task
  cfg.trigger_panic = true;      // restart, don't just log
  esp_task_wdt_reconfigure(&cfg);
  enableLoopWDT();
}

// For long work inside one loop() pass. Does nothing before begin().
inline void feed() {
  if (loopTaskWDTEnabled) esp_task_wdt_reset();
}

}  // namespace loop_watchdog

#endif
