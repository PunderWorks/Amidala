#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <canard.h>


#define PUNDERWORKS_POWER_EVENT_MAX_SIZE 4
#define PUNDERWORKS_POWER_EVENT_SIGNATURE (0x50A52C45A5503BD1ULL)
#define PUNDERWORKS_POWER_EVENT_ID 20600

#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
class punderworks_power_Event_cxx_iface;
#endif

struct punderworks_power_Event {
#if defined(__cplusplus) && defined(DRONECAN_CXX_WRAPPERS)
    using cxx_iface = punderworks_power_Event_cxx_iface;
#endif
    uint8_t circuit_id;
    uint8_t event;
    uint16_t argument;
};

#ifdef __cplusplus
extern "C"
{
#endif

uint32_t _punderworks_power_Event_encode(struct punderworks_power_Event* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
);
bool _punderworks_power_Event_decode(const CanardRxTransfer* transfer, struct punderworks_power_Event* msg);

static inline uint32_t punderworks_power_Event_encode(struct punderworks_power_Event* msg, uint8_t* buffer
#if CANARD_ENABLE_TAO_OPTION
    , bool tao
#endif
) {

    return _punderworks_power_Event_encode(msg, buffer
#if CANARD_ENABLE_TAO_OPTION
    , tao
#endif
    );

}

static inline bool punderworks_power_Event_decode(const CanardRxTransfer* transfer, struct punderworks_power_Event* msg) {

    return _punderworks_power_Event_decode(transfer, msg);

}

#if defined(CANARD_DSDLC_INTERNAL)
static inline void __punderworks_power_Event_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_Event* msg, bool tao);
static inline bool __punderworks_power_Event_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_Event* msg, bool tao);
void __punderworks_power_Event_encode(uint8_t* buffer, uint32_t* bit_ofs, struct punderworks_power_Event* msg, bool tao) {
    (void)buffer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;

    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->circuit_id);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 8, &msg->event);
    *bit_ofs += 8;
    canardEncodeScalar(buffer, *bit_ofs, 16, &msg->argument);
    *bit_ofs += 16;
}

/*
 decode punderworks_power_Event, return true on failure, false on success
*/
bool __punderworks_power_Event_decode(const CanardRxTransfer* transfer, uint32_t* bit_ofs, struct punderworks_power_Event* msg, bool tao) {
    (void)transfer;
    (void)bit_ofs;
    (void)msg;
    (void)tao;
    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->circuit_id);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 8, false, &msg->event);
    *bit_ofs += 8;

    canardDecodeScalar(transfer, *bit_ofs, 16, false, &msg->argument);
    *bit_ofs += 16;

    return false; /* success */
}
#endif
#ifdef CANARD_DSDLC_TEST_BUILD
struct punderworks_power_Event sample_punderworks_power_Event_msg(void);
#endif
#ifdef __cplusplus
} // extern "C"

#ifdef DRONECAN_CXX_WRAPPERS
#include <canard/cxx_wrappers.h>
BROADCAST_MESSAGE_CXX_IFACE(punderworks_power_Event, PUNDERWORKS_POWER_EVENT_ID, PUNDERWORKS_POWER_EVENT_SIGNATURE, PUNDERWORKS_POWER_EVENT_MAX_SIZE);
#endif
#endif
