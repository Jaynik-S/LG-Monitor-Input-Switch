// Native Windows transport for the LG UltraGear USB HID I2C bridge.
// Mirrors diagnostics/test_hid_i2c.py: open -> handshake -> DDC/CI Set VCP write -> read-back request -> ack.
#pragma once

#include <stdint.h>

namespace lg {

enum class HidResult {
    Ok = 0,           // bridge acknowledged the transaction with status 0
    DeviceNotFound,   // no 043E:9A8A MI_00 usage page FF00 interface present
    OpenFailed,
    HandshakeFailed,
    WriteFailed,
    BridgeError,      // bridge replied with a nonzero status
    NoAck,            // request sent, but no matching reply (physical result unknown)
};

const char* ToString(HidResult result);

// Sends one DDC/CI Set VCP Feature through the USB bridge.
// NOTE: HidResult::Ok only means the bridge completed the I2C transaction; it does NOT prove the
// monitor changed input (the standard input register cannot be read back on this monitor).
HidResult SetVcp(uint8_t code, uint16_t value, uint8_t source, bool verbose);

// Prints every matching HID interface (diagnostics for --list-hid). Returns the number of matches.
int ListBridgeDevices();

}  // namespace lg
