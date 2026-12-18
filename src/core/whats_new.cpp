// whats_new.cpp
// NVS storage for include/whats_new.h's update notice. Thin: the logic is in
// the header.

#include <Arduino.h>
#include <Preferences.h>
#include "core/whats_new.h"
#include "core/whats_new_store.h"
#include "version.h"

namespace {

constexpr const char *kNamespace = "amidala";
whats_new::Stored sState;

void save(const whats_new::Stored &s) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return;
  prefs.putString("fwver", s.version);
  prefs.putString("fwfrom", s.from);
  prefs.putBool("fwpend", s.pending);
  prefs.end();
}

}  // namespace

void whatsNewBoot() {
  whats_new::Stored before;
  Preferences prefs;
  if (prefs.begin(kNamespace, true)) {
    whats_new::copyVersion(before.version, prefs.getString("fwver", "").c_str());
    whats_new::copyVersion(before.from, prefs.getString("fwfrom", "").c_str());
    before.pending = prefs.getBool("fwpend", false);
    prefs.end();
  }
  sState = whats_new::onBoot(before, FIRMWARE_VERSION);
  if (!whats_new::same(sState, before)) save(sState);
}

const whats_new::Stored &whatsNewState() { return sState; }

void whatsNewSeen() {
  if (!sState.pending) return;
  sState = whats_new::seen(sState);
  save(sState);
}
