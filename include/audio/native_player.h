// native_player.h
// The full V2's audio player (src/native_player.cpp): I2S to the PCM5102A,
// WAV and MP3 from the SD card. Firmware only, and only where
// AMIDALA_HAS_NATIVE_AUDIO.
#pragma once

#include "core/board.h"

#if AMIDALA_HAS_NATIVE_AUDIO && !defined(UNIT_TEST)
#include "audio/native_audio.h"

// The player, started on first use; null if the I2S channel or its task
// couldn't be set up.
NativePlayerPort *nativePlayer();
#endif
