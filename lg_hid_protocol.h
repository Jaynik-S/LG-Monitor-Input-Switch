// LG UltraGear USB HID "I2C bridge" protocol (reverse-engineered from LG OnScreen Control).
// Pure packet construction / parsing, no I/O, so it can be unit-tested on any machine.
// Reference implementation: diagnostics/test_hid_i2c.py (every constant below mirrors it).
// Protocol notes: docs/ultragear-hid-protocol.md
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace lg {

constexpr uint16_t kVid = 0x043E;
constexpr uint16_t kPid = 0x9A8A;
constexpr uint16_t kUsagePage = 0xFF00;

constexpr size_t kReportSize = 64;            // payload bytes per report
constexpr size_t kBufferSize = kReportSize + 1;  // + leading report ID 0 on Windows

constexpr uint8_t kMarker = 0x29;
constexpr uint8_t kDdcSlave = 0x37;           // DDC/CI 7-bit address
constexpr uint8_t kDdcWriteAddr = 0x6E;       // 0x37 << 1, seed for DDC/CI checksum
constexpr uint8_t kCmdI2cWrite = 0x03;
constexpr uint8_t kCmdI2cRead = 0x04;

// Timing taken from the capture of OnScreen Control (~61 ms between commands).
constexpr unsigned kInterCommandDelayMs = 65;
constexpr unsigned kHandshakeTimeoutMs = 1500;
constexpr unsigned kWriteAckTimeoutMs = 500;
constexpr int kWriteAckAttempts = 3;

// Sequence numbers cycle 1..255 (0 is never used).
inline uint8_t NextSequence(uint8_t* sequence) {
    *sequence = static_cast<uint8_t>((*sequence % 255) + 1);
    return *sequence;
}

// Handshake captured from OnScreen Control; the bridge answers 0C 00 29 00 <version string>.
inline std::vector<uint8_t> BuildHandshake() {
    return { 0x0C, 0x00, 0x29, 0x01, 0x80, 0x1A, 0x06 };
}

inline bool IsHandshakeReply(const uint8_t* data, size_t length) {
    return length >= 4 && data[0] == 0x0C && data[1] == 0x00 && data[2] == kMarker && data[3] == 0x00;
}

// DDC/CI "Set VCP Feature": <source> 84 03 <code> <hi> <lo> <xor checksum seeded with 0x6E>.
inline std::vector<uint8_t> BuildSetVcpPayload(uint8_t code, uint16_t value, uint8_t source) {
    std::vector<uint8_t> payload = {
        source, 0x84, 0x03, code,
        static_cast<uint8_t>((value >> 8) & 0xFF),
        static_cast<uint8_t>(value & 0xFF),
    };
    uint8_t checksum = kDdcWriteAddr;
    for (uint8_t b : payload) {
        checksum = static_cast<uint8_t>(checksum ^ b);
    }
    payload.push_back(checksum);
    return payload;
}

// Native "I2C write" command: 08 <seq> 29 03 <len> 00 03 37 <ddc payload>.
inline std::vector<uint8_t> BuildWriteRequest(uint8_t sequence, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> request = {
        0x08, sequence, kMarker, kCmdI2cWrite,
        static_cast<uint8_t>(payload.size()), 0x00, 0x03, kDdcSlave,
    };
    request.insert(request.end(), payload.begin(), payload.end());
    return request;
}

// Native "I2C read" command that follows a write. The "bytes expected back" field is
// 0x26 for source 0x50 (vendor commands) and 0x0B otherwise, as in the reference.
inline std::vector<uint8_t> BuildReadRequest(uint8_t sequence, uint8_t source, const std::vector<uint8_t>& payload) {
    const uint8_t expectedBack = (source == 0x50) ? 0x26 : 0x0B;
    std::vector<uint8_t> request = {
        0x08, sequence, kMarker, kCmdI2cRead,
        expectedBack, 0x00, 0x0B, kDdcSlave,
    };
    request.insert(request.end(), payload.begin(), payload.end());
    return request;
}

// A reply belongs to our read request if byte 1 is its sequence and byte 2 is the marker.
inline bool IsReplyFor(const uint8_t* data, size_t length, uint8_t sequence) {
    return length >= 4 && data[1] == sequence && data[2] == kMarker;
}

}  // namespace lg
