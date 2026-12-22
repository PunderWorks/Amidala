// wcan_key_store.h
// The WirelessCAN network key in flash (NVS), never in config.txt
// (wireless_can_settings.h). Thin; nothing here worth a native test. On a
// board without CAN, nothing is stored and the key is never set.
#pragma once

#include <stdint.h>

#include "config/params.h"

// At boot: fills params.wcankey/wcankeyset from flash.
void loadWcanKey(AmidalaParameters &params);
// Stores a key (already checked by wcan::parseKey()) and puts it in params.
// False if flash wouldn't take it (params unchanged then).
bool saveWcanKey(AmidalaParameters &params, const uint8_t key[wcan::kKeyBytes]);
// Forgets the key.
bool clearWcanKey(AmidalaParameters &params);
