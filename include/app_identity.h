// app_identity.h
// This image's PunderWorks app descriptor (PunderCAN's app_descriptor.h):
// which board and hardware it's for and which version it is, at a fixed
// layout anyone can find in the .bin. Amidala's own Wi-Fi update checks an
// upload's descriptor against this one (ota_guard.h), and on boards with
// CAN, GetNodeInfo reports it.
//
// Defined in src/app_identity.cpp from version.h and board.h.
#pragma once

#include "punder_can/app_descriptor.h"

extern const punder_can::AppDescriptor kAmidalaAppDesc;
