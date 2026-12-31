// serial_labels.h
// The silkscreen names of the serial headers, for anything a person reads.
// The stored settings keep their own fixed values ("serial1", "serial2",
// "main": UART1, UART2 and UART0) on every board, so a config.txt means the
// same thing on V1 and V2; only the header each one is on differs (board.h).

#pragma once

#include "core/board.h"
#include "config/serial_assignment.h"

inline const char *serialPortLabel(SerialPortId p) {
    return (p == SerialPortId::kSerial2) ? UART2_SERIAL_LABEL : UART1_SERIAL_LABEL;
}

inline const char *optionalSerialPortLabel(OptionalSerialPort p) {
    switch (p) {
    case OptionalSerialPort::kSerial1: return UART1_SERIAL_LABEL;
    case OptionalSerialPort::kSerial2: return UART2_SERIAL_LABEL;
    case OptionalSerialPort::kMain: return MAIN_SERIAL_LABEL;
    default: return optionalSerialPortToString(p);
    }
}
