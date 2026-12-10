#pragma once
#include <punderworks.power.Command_req.h>
#include <punderworks.power.Command_res.h>

#define PUNDERWORKS_POWER_COMMAND_ID 220
#define PUNDERWORKS_POWER_COMMAND_SIGNATURE (0x53372AA63BFFA665ULL)

#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
#include <canard/cxx_wrappers.h>
SERVICE_MESSAGE_CXX_IFACE(punderworks_power_Command, PUNDERWORKS_POWER_COMMAND_ID, PUNDERWORKS_POWER_COMMAND_SIGNATURE, PUNDERWORKS_POWER_COMMAND_REQUEST_MAX_SIZE, PUNDERWORKS_POWER_COMMAND_RESPONSE_MAX_SIZE);
#endif
