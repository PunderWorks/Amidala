// test_rc_aux.cpp
// Unit tests for include/rc_aux.h (#212): CSV parse/format, boot/re-sync
// suppression, momentary (press, long press, invert, failsafe), 2-position,
// 3-position (including fast sweeps skipping mid), hysteresis, debounce,
// and 32-bit millis() rollover safety.

#include "arduino_mock.h"
#include "controllers/rc_aux.h"
#include <unity.h>
#include <vector>
#include <string>

struct MockDriver {
  std::vector<std::string> events;
  void processButton(unsigned num) { events.push_back("P:" + std::to_string(num)); }
  void noteButtonUp(unsigned num) { events.push_back("U:" + std::to_string(num)); }
  void processLongButton(unsigned num) { events.push_back("L:" + std::to_string(num)); }
  void processAltButton(unsigned num) { events.push_back("A:" + std::to_string(num)); }
  void toggleMute() { events.push_back("MUTE"); }
  void noteMuteBtnUp() { events.push_back("MUTEU"); }
};

void setUp(void) {}
void tearDown(void) {}

void test_parse_and_format_valid_and_invalid() {
  rcaux::SlotConfig cfg;
  TEST_ASSERT_TRUE(rcaux::parse("1,8,1,450", cfg));
  TEST_ASSERT_EQUAL_UINT8(1, cfg.mode);
  TEST_ASSERT_EQUAL_UINT8(8, cfg.sw);
  TEST_ASSERT_TRUE(cfg.invert);
  TEST_ASSERT_EQUAL_UINT16(450, cfg.thresh1);
  TEST_ASSERT_EQUAL_UINT16(0, cfg.thresh2);

  char buf[32];
  rcaux::format(cfg, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("1,8,1,450,0", buf);

  TEST_ASSERT_TRUE(rcaux::parse("3,1,0,300,700", cfg));
  TEST_ASSERT_EQUAL_UINT16(300, cfg.effectiveLow());
  TEST_ASSERT_EQUAL_UINT16(700, cfg.effectiveHigh());

  // Short form: single field resets optional fields
  TEST_ASSERT_TRUE(rcaux::parse("2", cfg));
  TEST_ASSERT_EQUAL_UINT8(2, cfg.mode);
  TEST_ASSERT_EQUAL_UINT8(0, cfg.sw);
  TEST_ASSERT_FALSE(cfg.invert);
  TEST_ASSERT_EQUAL_UINT16(500, cfg.effectiveMid());

  // Reject out-of-range / invalid
  TEST_ASSERT_FALSE(rcaux::parse("", cfg));
  TEST_ASSERT_FALSE(rcaux::parse(nullptr, cfg));
  TEST_ASSERT_FALSE(rcaux::parse("4,0,0", cfg));         // mode > 3
  TEST_ASSERT_FALSE(rcaux::parse("1,9,0", cfg));         // sw > 8
  TEST_ASSERT_FALSE(rcaux::parse("1,1,2", cfg));         // inv > 1
  TEST_ASSERT_FALSE(rcaux::parse("2,1,0,49", cfg));      // thresh < 50
  TEST_ASSERT_FALSE(rcaux::parse("2,1,0,951", cfg));     // thresh > 950
  TEST_ASSERT_FALSE(rcaux::parse("3,1,0,600,650", cfg)); // separation < 80
  TEST_ASSERT_FALSE(rcaux::parse("3,1,0,700,0", cfg));   // 700 > default 667
  TEST_ASSERT_FALSE(rcaux::parse("1,1,0,0,0,0", cfg));   // > 5 fields
  TEST_ASSERT_FALSE(rcaux::parse("1,x", cfg));
}

void test_boot_sync_does_not_fire_initial_position() {
  rcaux::SwitchProcessor proc;
  MockDriver drv;
  rcaux::SlotConfig c2{2, 1, false, 0, 0};
  rcaux::SlotConfig c3{3, 2, false, 0, 0};
  rcaux::SlotConfig cMom{1, 8, false, 0, 0};

  // Boot with 2-pos high, 3-pos mid, momentary already held high
  proc.update(0, c2, 900, 100, 3000, drv);
  proc.update(1, c3, 500, 100, 3000, drv);
  proc.update(2, cMom, 900, 100, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());

  // Releasing a boot-held momentary switch suppresses the phantom release
  proc.update(2, cMom, 100, 120, 3000, drv);
  proc.update(2, cMom, 100, 200, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());

  // Subsequent real press & release works cleanly
  proc.update(2, cMom, 900, 250, 3000, drv);
  proc.update(2, cMom, 900, 300, 3000, drv);
  proc.update(2, cMom, 100, 350, 3000, drv);
  proc.update(2, cMom, 100, 400, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("U:7", drv.events[0].c_str());  // slot 2 -> btnBase 1 + 2*3 = 7
}

void test_two_position_transitions_hysteresis_and_debounce() {
  rcaux::SwitchProcessor proc;
  MockDriver drv;
  rcaux::SlotConfig cfg{2, 1, false, 500, 0};  // slot 0: buttons 1 (low), 2 (high)

  proc.update(0, cfg, 100, 0, 3000, drv);
  TEST_ASSERT_EQUAL_UINT8(0, proc.stablePos(0));

  // Noise inside hysteresis band (520 < 530) must not transition
  proc.update(0, cfg, 520, 50, 3000, drv);
  proc.update(0, cfg, 520, 200, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());

  // Short glitch above threshold (< kDebounceMs = 40 ms) is ignored
  proc.update(0, cfg, 900, 210, 3000, drv);
  proc.update(0, cfg, 100, 235, 3000, drv);
  proc.update(0, cfg, 100, 300, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());

  // Valid transition Low -> High
  proc.update(0, cfg, 900, 310, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());  // waiting for debounce
  proc.update(0, cfg, 900, 350, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:2", drv.events[0].c_str());

  // Valid transition High -> Low
  proc.update(0, cfg, 100, 400, 3000, drv);
  proc.update(0, cfg, 100, 445, 3000, drv);
  TEST_ASSERT_EQUAL(2, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:1", drv.events[1].c_str());
}

void test_three_position_transitions_and_fast_sweep() {
  rcaux::SwitchProcessor proc;
  MockDriver drv;
  rcaux::SlotConfig cfg{3, 2, false, 0, 0};  // slot 1: buttons 4 (low), 5 (mid), 6 (high)

  proc.update(1, cfg, 100, 0, 3000, drv);    // boot in Low
  proc.update(1, cfg, 500, 50, 3000, drv);   // Low -> Mid
  proc.update(1, cfg, 500, 95, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:5", drv.events[0].c_str());

  proc.update(1, cfg, 900, 120, 3000, drv);  // Mid -> High
  proc.update(1, cfg, 900, 165, 3000, drv);
  TEST_ASSERT_EQUAL(2, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:6", drv.events[1].c_str());

  // Fast sweep High -> Mid (20ms) -> Low (40ms): Mid must NOT fire!
  proc.update(1, cfg, 500, 200, 3000, drv);
  proc.update(1, cfg, 100, 220, 3000, drv);  // switched target before 40ms debounce elapsed
  proc.update(1, cfg, 100, 245, 3000, drv);  // only 25ms since Low appeared -> not yet
  TEST_ASSERT_EQUAL(2, (int)drv.events.size());
  proc.update(1, cfg, 100, 265, 3000, drv);  // 45ms in Low -> fires Low directly
  TEST_ASSERT_EQUAL(3, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:4", drv.events[2].c_str());
}

void test_momentary_long_press_invert_and_failsafe() {
  rcaux::SwitchProcessor proc;
  MockDriver drv;
  rcaux::SlotConfig cfg{1, 8, false, 0, 0};  // slot 5: button 16

  proc.update(5, cfg, 100, 0, 3000, drv);
  // Press at 100, debounced at 140
  proc.update(5, cfg, 900, 100, 3000, drv);
  proc.update(5, cfg, 900, 140, 3000, drv);
  // Hold between PPM frames via tickTimers past 3000 ms (140 + 3001 = 3141)
  proc.tickTimers(3141, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("L:16", drv.events[0].c_str());
  // Release must NOT fire trailing short press
  proc.update(5, cfg, 100, 3200, 3000, drv);
  proc.update(5, cfg, 100, 3250, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());

  // Invert momentary + failsafe mid-hold
  rcaux::SlotConfig invCfg{1, 8, true, 0, 0};
  drv.events.clear();
  proc.update(5, invCfg, 900, 4000, 3000, drv);  // re-sync due to invert change (high=released)
  proc.update(5, invCfg, 100, 4020, 3000, drv);  // low = active when inverted
  proc.update(5, invCfg, 100, 4065, 3000, drv);  // debounced press
  proc.onFailsafe();                             // signal lost mid-hold
  proc.update(5, invCfg, 900, 5000, 3000, drv);  // signal returns released
  proc.update(5, invCfg, 900, 5100, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());          // no phantom release fired!
}

// 32-bit millis() rollover test crossing UINT32_MAX (~49.7-day wrap).
void test_millis_rollover_debounce_and_long_press() {
  rcaux::SwitchProcessor proc;
  MockDriver drv;
  rcaux::SlotConfig c2{2, 1, false, 0, 0};    // slot 0: btn 1/2
  rcaux::SlotConfig cMom{1, 8, false, 0, 0};  // slot 1: btn 4

  proc.update(0, c2, 100, 0xFFFFFFD0u, 3000, drv);
  proc.update(1, cMom, 100, 0xFFFFFFD0u, 3000, drv);

  // Start debounce at 0xFFFFFFE8u, complete at 0x00000018u (elapsed 48 ms >= 40 ms)
  proc.update(0, c2, 900, 0xFFFFFFE8u, 3000, drv);
  proc.update(1, cMom, 900, 0xFFFFFFE8u, 3000, drv);
  TEST_ASSERT_TRUE(drv.events.empty());

  proc.update(0, c2, 900, 0x00000005u, 3000, drv);  // elapsed 29 ms (< 40)
  TEST_ASSERT_TRUE(drv.events.empty());

  proc.update(0, c2, 900, 0x00000018u, 3000, drv);  // elapsed 48 ms -> fires P:2
  proc.update(1, cMom, 900, 0x00000018u, 3000, drv);
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("P:2", drv.events[0].c_str());

  // Long-press started at 0xFFFFFC00u, crossing 0 -> triggers after > 3000 ms
  proc.resetSlot(1);
  proc.update(1, cMom, 100, 0xFFFFFA00u, 3000, drv);
  proc.update(1, cMom, 900, 0xFFFFFC00u, 3000, drv);
  proc.update(1, cMom, 900, 0xFFFFFC30u, 3000, drv);  // debounced press at 0xFFFFFC30u
  proc.tickTimers(0x000007E0u, 3000, drv);            // elapsed 0xBB0 = 2992 ms (< 3000)
  TEST_ASSERT_EQUAL(1, (int)drv.events.size());
  proc.tickTimers(0x000007F0u, 3000, drv);            // elapsed 0xBC0 = 3008 ms (> 3000)
  TEST_ASSERT_EQUAL(2, (int)drv.events.size());
  TEST_ASSERT_EQUAL_STRING("L:4", drv.events[1].c_str());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_and_format_valid_and_invalid);
  RUN_TEST(test_boot_sync_does_not_fire_initial_position);
  RUN_TEST(test_two_position_transitions_hysteresis_and_debounce);
  RUN_TEST(test_three_position_transitions_and_fast_sweep);
  RUN_TEST(test_momentary_long_press_invert_and_failsafe);
  RUN_TEST(test_millis_rollover_debounce_and_long_press);
  return UNITY_END();
}
