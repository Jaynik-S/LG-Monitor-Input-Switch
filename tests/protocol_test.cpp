// Byte-for-byte check of lg_hid_protocol.h against packets emitted by the reference
// implementation (diagnostics/test_hid_i2c.py, captured with dump_reference_packets.py).
#include "../lg_hid_protocol.h"

#include <stdio.h>

#include <vector>

namespace {

int failures = 0;

void Expect(const char* name, const std::vector<uint8_t>& actual, const std::vector<uint8_t>& expected) {
    if (actual == expected) {
        printf("PASS %s\n", name);
        return;
    }
    ++failures;
    printf("FAIL %s\n  expected:", name);
    for (uint8_t b : expected) printf(" %02X", b);
    printf("\n  actual:  ");
    for (uint8_t b : actual) printf(" %02X", b);
    printf("\n");
}

void ExpectTrue(const char* name, bool condition) {
    printf("%s %s\n", condition ? "PASS" : "FAIL", name);
    if (!condition) ++failures;
}

}  // namespace

int main() {
    Expect("handshake", lg::BuildHandshake(), { 0x0C, 0x00, 0x29, 0x01, 0x80, 0x1A, 0x06 });

    // First command after the handshake uses sequence 1 (write) and 2 (read).
    uint8_t seq = 0;
    const uint8_t writeSeq = lg::NextSequence(&seq);
    const uint8_t readSeq = lg::NextSequence(&seq);
    ExpectTrue("sequence starts at 1 then 2", writeSeq == 1 && readSeq == 2);

    // UltraGear -> DisplayPort: 0xF4 = 0x00D0, source 0x50.
    const auto dp = lg::BuildSetVcpPayload(0xF4, 0x00D0, 0x50);
    Expect("dp payload", dp, { 0x50, 0x84, 0x03, 0xF4, 0x00, 0xD0, 0x9D });
    Expect("dp write", lg::BuildWriteRequest(writeSeq, dp),
           { 0x08, 0x01, 0x29, 0x03, 0x07, 0x00, 0x03, 0x37, 0x50, 0x84, 0x03, 0xF4, 0x00, 0xD0, 0x9D });
    Expect("dp read", lg::BuildReadRequest(readSeq, 0x50, dp),
           { 0x08, 0x02, 0x29, 0x04, 0x26, 0x00, 0x0B, 0x37, 0x50, 0x84, 0x03, 0xF4, 0x00, 0xD0, 0x9D });

    // UltraGear -> HDMI 2: 0xF4 = 0x0091, source 0x50.
    const auto hdmi2 = lg::BuildSetVcpPayload(0xF4, 0x0091, 0x50);
    Expect("hdmi2 payload", hdmi2, { 0x50, 0x84, 0x03, 0xF4, 0x00, 0x91, 0xDC });
    Expect("hdmi2 write", lg::BuildWriteRequest(writeSeq, hdmi2),
           { 0x08, 0x01, 0x29, 0x03, 0x07, 0x00, 0x03, 0x37, 0x50, 0x84, 0x03, 0xF4, 0x00, 0x91, 0xDC });
    Expect("hdmi2 read", lg::BuildReadRequest(readSeq, 0x50, hdmi2),
           { 0x08, 0x02, 0x29, 0x04, 0x26, 0x00, 0x0B, 0x37, 0x50, 0x84, 0x03, 0xF4, 0x00, 0x91, 0xDC });

    // Source 0x51 uses 0x0B as the "bytes expected back" field.
    const auto standard = lg::BuildSetVcpPayload(0x60, 0x000F, 0x51);
    const auto stdRead = lg::BuildReadRequest(readSeq, 0x51, standard);
    ExpectTrue("source 0x51 expected-back is 0x0B", stdRead[4] == 0x0B);

    // Sequence wraps 255 -> 1 and never yields 0.
    uint8_t wrap = 254;
    const uint8_t a = lg::NextSequence(&wrap);
    const uint8_t b = lg::NextSequence(&wrap);
    ExpectTrue("sequence wraps 255 -> 1", a == 255 && b == 1);

    // Reply classification.
    const uint8_t hs[] = { 0x0C, 0x00, 0x29, 0x00, 'v', '1', 0 };
    ExpectTrue("handshake reply accepted", lg::IsHandshakeReply(hs, sizeof(hs)));
    const uint8_t badHs[] = { 0x0C, 0x00, 0x29, 0x01 };
    ExpectTrue("handshake reply rejects nonzero status", !lg::IsHandshakeReply(badHs, sizeof(badHs)));
    ExpectTrue("handshake reply rejects short reply", !lg::IsHandshakeReply(hs, 3));
    const uint8_t reply[] = { 0x0C, 0x02, 0x29, 0x00 };
    ExpectTrue("reply matches sequence", lg::IsReplyFor(reply, sizeof(reply), 2));
    ExpectTrue("reply for other sequence ignored", !lg::IsReplyFor(reply, sizeof(reply), 1));

    printf(failures == 0 ? "\nALL PASSED\n" : "\n%d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
