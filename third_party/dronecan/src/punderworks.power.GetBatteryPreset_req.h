#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <canard.h>


#define PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_MAX_SIZE 1
#define PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_SIGNATURE (0xEED447E0DF4DCAB3ULL)
#define PUNDERWORKS_POWER_GETBATTERYPRESET_REQUEST_ID 221

#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
class punderworks_power_GetBatteryPreset_cxx_iface;
#endif

struct punderworks_power_GetBatteryPresetRequest {
#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
    using cxx_iface = punderworks_power_GetBatteryPreset_cxx_iface;
#endif
    uint8_t index;
};

#ifdef __cplusplus
extern "C"
{
#endif

uint32_t _punderworks_power_GetBatteryPresetRequest_encode(struct punderworks_power_GetBatteryPresetRequest* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
);
bool _punderworks_power_GetBatteryPresetRequest_decode(const CanardRxTransfer* transfer, struct punderworks_power_GetBatteryPresetRequest* msg);

static inline uint32_t punderworks_power_GetBatteryPresetRequest_encode(struct punderworks_power_GetBatteryPresetRequest* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
) {

    return _punderworks_power_GetBatteryPresetRequest_encode(msg, buffer
#if CANARD_ENABLE_TAO_OPTION
    , tao
#endif
    );

}

static inline bool punderworks_power_GetBatteryPresetRequest_decode(const CanardRxTransfer* transfer, struct punderworks_power_GetBatteryPresetRequest* msg) {

    return _punderworks_power_GetBatteryPresetRequest_decode(transfer, msg);

}

#if defined(CANARD_DSDLC_INTERNAL)
static inline void __punderworks_power_GetBatteryPresetRequest_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetRequest* msg, bool tao);
static inline bool __punderworks_power_GetBatteryPresetRequest_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetRequest* msg, bool tao);
void __punderworks_power_GetBatteryPresetRequest_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetRequest* msg, bool tao) {
    (void)buffer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;

    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->index);
    *bit_ofs += 8;
}

/*
 decode punderworks_power_GetBatteryPresetRequest, return true on failure, false on success
*/
bool __punderworks_power_GetBatteryPresetRequest_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetRequest* msg, bool tao) {
    (void)transfer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;
    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->index);
    *bit_ofs += 8;

    return false; /* success */
}
#endif
#ifdef CANARD_DSDLC_TEST_BUILD
struct punderworks_power_GetBatteryPresetRequest sample_punderworks_power_GetBatteryPresetRequest_msg(void);
#endif
#ifdef __cplusplus
} // extern "C"

#ifdef DRONECAN_CXX_WRAPPERS
#include <canard/cxx_wrappers.h>
#endif
#endif
