// ota_guard.h
// Checks a firmware image uploaded for Amidala's own Wi-Fi update before
// it's switched to: it must carry exactly one PunderWorks app descriptor
// (PunderCAN's app_descriptor.h), for Amidala, on this board's hardware. So
// a V2 image can't go onto V2 Lite (or V1), and a power board's image can't
// go onto Amidala at all.
//
// The image streams in chunk by chunk (feed()) while it's written to the
// inactive slot; verdict() decides at the end, before Update.end() makes it
// the boot image, so a refused image never runs.
//
// An image with no descriptor (an Amidala release from before they had one,
// or not Amidala) is refused unless the user ticked "install anyway"
// (force). A descriptor for another board or hardware is refused even then.
//
// Plain C++, no Arduino: natively testable.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "punder_can/app_descriptor.h"

// A readable name for the Amidala hardware a descriptor's range is for.
inline const char *amidalaBoardName(uint8_t hwMajor, uint8_t hwMinor) {
  if (hwMajor == 1) return "Amidala V1";
  if (hwMajor == 2) return hwMinor >= 100 && hwMinor <= 199 ? "Amidala V2 Lite" : "Amidala V2";
  return nullptr;
}

class OtaImageGuard {
public:
  // own: this image's descriptor; hwMinor: this board's hardware minor.
  OtaImageGuard(const punder_can::AppDescriptor &own, uint8_t hwMinor) : fOwn(own), fHwMinor(hwMinor) {}

  void begin(bool force) {
    fScanner.reset();
    fForce = force;
    fReason[0] = '\0';
  }

  void feed(const uint8_t *data, size_t len) { fScanner.feed(data, len); }

  // nullptr: install it. Otherwise why not, for the user.
  const char *verdict() {
    uint32_t n = fScanner.count();
    if (n == 0) {
      if (fForce) return nullptr;
      return set("This image doesn't say which board it's for. It may be an older Amidala release, "
                 "from before images carried it, or not Amidala firmware. Tick \"Install anyway\" to "
                 "flash it.");
    }
    if (n > 1) {
      if (fForce) return nullptr;
      return set("This image describes more than one board, so it can't be checked. Tick \"Install "
                 "anyway\" to flash it.");
    }
    const punder_can::AppDescriptor &d = fScanner.found();
    if (strncmp(d.board, fOwn.board, punder_can::AppDescriptor::kBoardLen) != 0) {
      char board[punder_can::AppDescriptor::kBoardLen + 1];
      memcpy(board, d.board, punder_can::AppDescriptor::kBoardLen);
      board[punder_can::AppDescriptor::kBoardLen] = '\0';
      snprintf(fReason, sizeof(fReason), "This image is for another board (%s), not Amidala.", board);
      return fReason;
    }
    if (!d.fits(fOwn.hwMajor, fHwMinor)) {
      const char *theirs = amidalaBoardName(d.hwMajor, d.hwMinorMin);
      const char *mine = amidalaBoardName(fOwn.hwMajor, fHwMinor);
      snprintf(fReason, sizeof(fReason), "This image is for %s, and this board is %s.",
               theirs ? theirs : "other Amidala hardware", mine ? mine : "different");
      return fReason;
    }
    return nullptr;
  }

  // The uploaded image's descriptor, when it had exactly one.
  const punder_can::AppDescriptor *found() const { return fScanner.count() == 1 ? &fScanner.found() : nullptr; }

private:
  const char *set(const char *text) {
    snprintf(fReason, sizeof(fReason), "%s", text);
    return fReason;
  }

  const punder_can::AppDescriptor &fOwn;
  uint8_t fHwMinor;
  bool fForce = false;
  punder_can::AppDescriptorScanner fScanner;
  char fReason[192] = {0};
};
