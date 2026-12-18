// whats_new_store.h
// The update notice kept in NVS (src/whats_new.cpp; logic in whats_new.h).
#pragma once

#include "core/whats_new.h"

// Once at boot: notes whether this boot is the first since an update.
void whatsNewBoot();
// What's stored now.
const whats_new::Stored &whatsNewState();
// The update page has shown the notice: stop showing it.
void whatsNewSeen();
