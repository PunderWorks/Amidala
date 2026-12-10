#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <canard.h>


#define PUNDERWORKS_POWER_BOARDSTATUS_MAX_SIZE 7
#define PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE (0x1B0A60DB071677B7ULL)
#define PUNDERWORKS_POWER_BOARDSTATUS_ID 20601

#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
class punderworks_power_BoardStatus_cxx_iface;
#endif

struct punderworks_power_BoardStatus {
#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
    using cxx_iface = punderworks_power_BoardStatus_cxx_iface;
#endif
    uint8_t circuit_id;
    uint16_t status_flags;
    uint8_t preset_id;
    int8_t board_temp_c;
    float vbat_adc;
};

#ifdef __cplusplus
extern "C"
{
#endif

uint32_t _punderworks_power_BoardStatus_encode(struct punderworks_power_BoardStatus* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
);
bool _punderworks_power_BoardStatus_decode(const CanardRxTransfer* transfer, struct punderworks_power_BoardStatus* msg);

static inline uint32_t punderworks_power_BoardStatus_encode(struct punderworks_power_BoardStatus* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
) {

    return _punderworks_power_BoardStatus_encode(msg, buffer
#if CANARD_ENABLE_TAO_OPTION
    , tao
#endif
    );

}

static inline bool punderworks_power_BoardStatus_decode(const CanardRxTransfer* transfer, struct punderworks_power_BoardStatus* msg) {

    return _punderworks_power_BoardStatus_decode(transfer, msg);

}

#if defined(CANARD_DSDLC_INTERNAL)
static inline void __punderworks_power_BoardStatus_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_BoardStatus* msg, bool tao);
static inline bool __punderworks_power_BoardStatus_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_BoardStatus* msg, bool tao);
void __punderworks_power_BoardStatus_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_BoardStatus* msg, bool tao) {
    (void)buffer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;

    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->circuit_id);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 16, &msg->status_flags);
    *bit_ofs += 16;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->preset_id);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->board_temp_c);
    *bit_ofs += 8;
    {
        uint16_t float16_val = canardConvertNativeFloatToFloat16(msg->vbat_adc);
        canardEncodeScalar(buffer, *bit_ofs, 16, &float16_val);
    }
    *bit_ofs += 16;
}

/*
 decode punderworks_power_BoardStatus, return true on failure, false on success
*/
bool __punderworks_power_BoardStatus_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_BoardStatus* msg, bool tao) {
    (void)transfer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;
    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->circuit_id);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 16, false, &msg->status_flags);
    *bit_ofs += 16;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->preset_id);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, true, &msg->board_temp_c);
    *bit_ofs += 8;

    {
        uint16_t float16_val;
        canardDecodeScalar(transfer, *bit_ofs, 16, true, &float16_val);
        msg->vbat_adc = canardConvertFloat16ToNativeFloat(float16_val);
    }
    *bit_ofs += 16;

    return false; /* success */
}
#endif
#ifdef CANARD_DSDLC_TEST_BUILD
struct punderworks_power_BoardStatus sample_punderworks_power_BoardStatus_msg(void);
#endif
#ifdef __cplusplus
} // extern "C"

#ifdef DRONECAN_CXX_WRAPPERS
#include <canard/cxx_wrappers.h>
BROADCAST_MESSAGE_CXX_IFACE(punderworks_power_BoardStatus, PUNDERWORKS_POWER_BOARDSTATUS_ID, PUNDERWORKS_POWER_BOARDSTATUS_SIGNATURE, PUNDERWORKS_POWER_BOARDSTATUS_MAX_SIZE);
#endif
#endif
