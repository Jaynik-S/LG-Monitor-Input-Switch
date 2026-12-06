
import hid
import time
from functools import reduce
from operator import xor

VID = 0x043E
PID = 0x9A8A

REPORT_SIZE = 64
BUFFER_SIZE = 65
MARKER = 0x29

devices = [
    d for d in hid.enumerate(VID, PID)
    if d["interface_number"] == 0
    and d["usage_page"] == 0xFF00
]

if len(devices) != 1:
    raise RuntimeError("Expected exactly one HID I2C interface")

device = hid.device()
device.open_path(devices[0]["path"])

sequence = 0


def next_sequence():
    global sequence
    sequence = (sequence % 255) + 1
    return sequence


def send(payload):
    payload = bytes(payload)

    if len(payload) > REPORT_SIZE:
        raise ValueError("Payload too large")

    # Windows HIDAPI requires a zero report ID.
    report = b"\x00" + payload.ljust(REPORT_SIZE, b"\x00")

    print("TX:", payload.hex(" ").upper())

    written = device.write(report)
    print(f"Bytes written: {written}/{BUFFER_SIZE}")

    if written != BUFFER_SIZE:
        raise RuntimeError("Unexpected HID write length")


def receive(timeout=1000):
    response = bytes(device.read(BUFFER_SIZE, timeout))

    if response:
        print("RX:", response.hex(" ").upper())
    else:
        print("RX: timeout")

    return response


def initialize():
    print("\n--- USB INITIALIZATION ---")

    # Exact handshake captured from LG OnScreen Control.
    send([0x0C, 0x00, 0x29, 0x01, 0x80, 0x1A, 0x06])

    response = receive(1500)

    if response[:4] == bytes([0x0C, 0x00, 0x29, 0x00]):
        print("SUCCESS: LG USB handshake")

        version = response[4:].split(b"\x00")[0]
        print("USB bridge version:", version.decode(
            "ascii", errors="replace"
        ))

        return True

    print("Handshake not confirmed")
    return False


def parse_vcp_response(response, code, expected_seq):
    # Expected LG USB response header:
    # Length, sequence, 0x29, status
    if len(response) < 15:
        return None

    if response[1] != expected_seq:
        print("Unexpected sequence number")
        return None

    if response[2] != MARKER:
        print("Unexpected protocol marker")
        return None

    if response[3] != 0:
        print(f"USB status: 0x{response[3]:02X}")
        return None

    # Locate and validate the complete DDC/CI frame.
    for offset in range(len(response) - 10):
        frame = response[offset:offset + 11]

        if frame[:3] != bytes([0x6E, 0x88, 0x02]):
            continue

        if frame[4] != code:
            continue

        if reduce(xor, frame, 0x50) != 0:
            print("Invalid DDC/CI checksum")
            continue

        if frame[3] != 0:
            print(f"VCP error: 0x{frame[3]:02X}")
            return None

        maximum = int.from_bytes(frame[6:8], "big")
        current = int.from_bytes(frame[8:10], "big")

        return current, maximum

    return None


def read_vcp(code):
    print(f"\n--- GET VCP 0x{code:02X} ---")

    # Standard DDC/CI Get VCP request.
    payload = [0x51, 0x82, 0x01, code]
    payload.append(reduce(xor, payload, 0x6E))

    # Native LG USB I2C write command.
    write_request = [
        0x08,
        next_sequence(),
        MARKER,
        0x03,
        len(payload),
        0x00,
        0x03,
        0x37
    ] + payload

    send(write_request)

    # OSC waited approximately 61 ms between commands.
    time.sleep(0.065)

    # Native LG USB I2C read command.
    read_seq = next_sequence()

    read_request = [
        0x08,
        read_seq,
        MARKER,
        0x04,
        0x0B,
        0x00,
        0x0B,
        0x37
    ] + payload

    send(read_request)

    for attempt in range(3):
        response = receive(1000)

        if not response:
            continue

        result = parse_vcp_response(
            response, code, read_seq
        )

        if result is not None:
            current, maximum = result

            print(
                f"SUCCESS: VCP 0x{code:02X} = "
                f"{current}/{maximum}"
            )
            print(f"Current (hex): 0x{current:04X}")

            return current

        print("No matching VCP reply in packet")

    print("FAILED: No valid DDC/CI response")
    return None



def set_vcp(code, value, source=0x51):
    print(f"\n--- SET VCP 0x{code:02X} ---")
    print(f"Value: 0x{value:04X}")
    print(f"Source: 0x{source:02X}")

    payload = [
        source,
        0x84,
        0x03,
        code,
        (value >> 8) & 0xFF,
        value & 0xFF
    ]

    payload.append(reduce(xor, payload, 0x6E))

    write_request = [
        0x08,
        next_sequence(),
        MARKER,
        0x03,
        len(payload),
        0x00,
        0x03,
        0x37
    ] + payload

    send(write_request)
    time.sleep(0.065)

    # Based on the reference LG implementation.
    expected_back = 0x26 if source == 0x50 else 0x0B

    read_seq = next_sequence()

    read_request = [
        0x08,
        read_seq,
        MARKER,
        0x04,
        expected_back,
        0x00,
        0x0B,
        0x37
    ] + payload

    send(read_request)

    for _ in range(3):
        response = receive(500)

        if not response:
            continue

        if response[1:3] != bytes([read_seq, MARKER]):
            continue

        print(f"USB bridge status: 0x{response[3]:02X}")

        if response[3] == 0:
            print("USB bridge transaction completed")
        else:
            print("USB bridge reported nonzero status")

        return response

    print("No matching write response received")
    print("Verify the actual monitor setting manually")

    return None


import argparse

parser = argparse.ArgumentParser()

parser.add_argument(
    "action",
    choices=[
        "read",
        "brightness",
        "hdmi2",
        "dp",
        "hdmi2-standard",
        "dp-standard"
    ]
)

args = parser.parse_args()

try:
    print("Connected to LG UltraGear HID I2C")

    if not initialize():
        raise RuntimeError("Initialization failed")

    time.sleep(0.065)

    if args.action == "read":
        for code in [0xC9, 0x10, 0x12, 0x60, 0xF4, 0xF5]:
            read_vcp(code)
            time.sleep(0.1)

    elif args.action == "brightness":
        original = read_vcp(0x10)

        if original is None:
            raise RuntimeError("Cannot read original brightness")

        target = 50 if original != 50 else 75

        try:
            set_vcp(0x10, target)

            time.sleep(1)

            actual = read_vcp(0x10)

            if actual == target:
                print("SUCCESS: USB brightness write verified")
            else:
                print("FAILED: Brightness write not verified")

            time.sleep(3)

        finally:
            print("Restoring original brightness")
            set_vcp(0x10, original)
            time.sleep(0.5)
            read_vcp(0x10)

    elif args.action == "hdmi2":
        set_vcp(0xF4, 0x0091, source=0x50)

    elif args.action == "dp":
        set_vcp(0xF4, 0x00D0, source=0x50)

    elif args.action == "hdmi2-standard":
        set_vcp(0x60, 0x0012, source=0x51)

    elif args.action == "dp-standard":
        set_vcp(0x60, 0x000F, source=0x51)

finally:
    device.close()
    print("\nHID connection closed")
