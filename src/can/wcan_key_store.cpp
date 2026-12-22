// wcan_key_store.cpp
// NVS storage for the WirelessCAN network key (wcan_key_store.h).

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#include "can/wcan_key_store.h"
#include "core/board.h"

namespace {
constexpr const char *kNamespace = "wcan";
constexpr const char *kKey = "key";
}  // namespace

void loadWcanKey(AmidalaParameters &params) {
  memset(params.wcankey, 0, sizeof(params.wcankey));
  params.wcankeyset = false;
#if AMIDALA_HAS_CAN
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return;
  uint8_t k[wcan::kKeyBytes];
  if (prefs.getBytes(kKey, k, sizeof(k)) == sizeof(k) && !wcan::keyIsZero(k)) {
    memcpy(params.wcankey, k, sizeof(k));
    params.wcankeyset = true;
  }
  memset(k, 0, sizeof(k));
  prefs.end();
#endif
}

bool saveWcanKey(AmidalaParameters &params, const uint8_t key[wcan::kKeyBytes]) {
#if AMIDALA_HAS_CAN
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return false;
  bool ok = prefs.putBytes(kKey, key, wcan::kKeyBytes) == wcan::kKeyBytes;
  prefs.end();
  if (!ok) return false;
  memcpy(params.wcankey, key, wcan::kKeyBytes);
  params.wcankeyset = true;
  return true;
#else
  (void)params;
  (void)key;
  return false;
#endif
}

bool clearWcanKey(AmidalaParameters &params) {
  memset(params.wcankey, 0, sizeof(params.wcankey));
  params.wcankeyset = false;
#if AMIDALA_HAS_CAN
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return false;
  bool ok = prefs.remove(kKey) || !prefs.isKey(kKey);
  prefs.end();
  return ok;
#else
  return true;
#endif
}
