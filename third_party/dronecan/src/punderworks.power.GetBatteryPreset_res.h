#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <canard.h>


#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_MAX_SIZE 41
#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_SIGNATURE (0xEED447E0DF4DCAB3ULL)
#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_ID 221

#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_CHEM_LIION 1
#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_CHEM_LIPO 2
#define PUNDERWORKS_POWER_GETBATTERYPRESET_RESPONSE_CHEM_LIFEPO4 3

#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
class punderworks_power_GetBatteryPreset_cxx_iface;
#endif

struct punderworks_power_GetBatteryPresetResponse {
#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
    using cxx_iface = punderworks_power_GetBatteryPreset_cxx_iface;
#endif
    uint8_t index;
    uint8_t count;
    uint8_t preset_id;
    uint8_t chemistry;
    uint8_t cells;
    float full_v;
    float empty_v;
    struct { uint8_t len; uint8_t data[31]; }name;
};

#ifdef __cplusplus
extern "C"
{
#endif

uint32_t _punderworks_power_GetBatteryPresetResponse_encode(struct punderworks_power_GetBatteryPresetResponse* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
);
bool _punderworks_power_GetBatteryPresetResponse_decode(const CanardRxTransfer* transfer, struct punderworks_power_GetBatteryPresetResponse* msg);

static inline uint32_t punderworks_power_GetBatteryPresetResponse_encode(struct punderworks_power_GetBatteryPresetResponse* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
) {

    return _punderworks_power_GetBatteryPresetResponse_encode(msg, buffer
#if CANARD_ENABLE_TAO_OPTION
    , tao
#endif
    );

}

static inline bool punderworks_power_GetBatteryPresetResponse_decode(const CanardRxTransfer* transfer, struct punderworks_power_GetBatteryPresetResponse* msg) {

    return _punderworks_power_GetBatteryPresetResponse_decode(transfer, msg);

}

#if defined(CANARD_DSDLC_INTERNAL)
static inline void __punderworks_power_GetBatteryPresetResponse_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetResponse* msg, bool tao);
static inline bool __punderworks_power_GetBatteryPresetResponse_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetResponse* msg, bool tao);
void __punderworks_power_GetBatteryPresetResponse_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetResponse* msg, bool tao) {
    (void)buffer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;

    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->index);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->count);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->preset_id);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->chemistry);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->cells);
    *bit_ofs += 8;
    {
        uint16_t float16_val = canardConvertNativeFloatToFloat16(msg->full_v);
        canardEncodeScalar(buffer, *bit_ofs, 16, &float16_val);
    }
    *bit_ofs += 16;
    {
        uint16_t float16_val = canardConvertNativeFloatToFloat16(msg->empty_v);
        canardEncodeScalar(buffer, *bit_ofs, 16, &float16_val);
    }
    *bit_ofs += 16;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
    const uint8_t name_len = msg->name.len > 31 ? 31 : msg->name.len;
#pragma GCC diagnostic pop
    if (!tao) {
        canardEncodeScalar(buffer, *bit_ofs, 5, &name_len);
        *bit_ofs += 5;
    }
    for (size_t i=0; i < name_len; i++) {
        canardEncodeScalar(buffer, *bit_ofs, 8, &msg->name.data[i]);
        *bit_ofs += 8;
    }
}

/*
 decode punderworks_power_GetBatteryPresetResponse, return true on failure, false on success
*/
bool __punderworks_power_GetBatteryPresetResponse_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_GetBatteryPresetResponse* msg, bool tao) {
    (void)transfer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;
    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->index);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->count);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->preset_id);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->chemistry);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->cells);
    *bit_ofs += 8;

    {
        uint16_t float16_val;
        canardDecodeScalar(transfer, *bit_ofs, 16, true, &float16_val);
        msg->full_v = canardConvertFloat16ToNativeFloat(float16_val);
    }
    *bit_ofs += 16;

    {
        uint16_t float16_val;
        canardDecodeScalar(transfer, *bit_ofs, 16, true, &float16_val);
        msg->empty_v = canardConvertFloat16ToNativeFloat(float16_val);
    }
    *bit_ofs += 16;

    if (!tao) {
        canardDecodeScalar(transfer, *bit_ofs, 5, false, &msg->name.len);
        *bit_ofs += 5;
    } else {
        msg->name.len = ((transfer->payload_len*8)-*bit_ofs)/8;
    }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
    if (msg->name.len > 31) {
        return true; /* invalid value */
    }
#pragma GCC diagnostic pop
    for (size_t i=0; i < msg->name.len; i++) {
        canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->name.data[i]);
        *bit_ofs += 8;
    }

    return false; /* success */
}
#endif
#ifdef CANARD_DSDLC_TEST_BUILD
struct punderworks_power_GetBatteryPresetResponse sample_punderworks_power_GetBatteryPresetResponse_msg(void);
#endif
#ifdef __cplusplus
} // extern "C"

#ifdef DRONECAN_CXX_WRAPPERS
#include <canard/cxx_wrappers.h>
#endif
#endif
