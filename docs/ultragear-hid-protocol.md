# LG UltraGear 32GQ850-B: USB HID input switching

The 32GQ850-B ignores DDC/CI input-switch commands that arrive over DisplayPort (VCP `0x60` and vendor `0xF4` are both
dropped, see the README history). It **does** accept the same DDC/CI frames when they are tunnelled through its **USB
upstream (USB-B) port**, which LG OnScreen Control uses. The monitor exposes a vendor HID interface that acts as an
I2C bridge to its DDC/CI slave.

Reference implementation (the source of truth for everything below): [`diagnostics/test_hid_i2c.py`](../diagnostics/test_hid_i2c.py).
Native implementation: [`lg_hid_protocol.h`](../lg_hid_protocol.h) (packets) and [`lg_hid.cpp`](../lg_hid.cpp) (Windows transport).

## Device identification

| Property | Value |
| --- | --- |
| VID / PID | `043E` / `9A8A` |
| Interface | `MI_00` (device path contains `mi_00`) |
| Usage page | `0xFF00` (vendor defined) |
| Report size | 64 bytes of payload; Windows buffer is 65 bytes (leading report ID `0x00`) |

Exactly one interface must match; otherwise the utility reports "not found" (exit code 2) and sends nothing.

## Transport (Windows)

* Open the interface with `GENERIC_READ|GENERIC_WRITE`, shared read/write, `FILE_FLAG_OVERLAPPED`.
* **Write:** `WriteFile` of 65 bytes: `00` + payload zero-padded to 64 bytes.
* **Read:** `ReadFile` of `InputReportByteLength` bytes with a timeout (overlapped + `CancelIoEx`). A leading `00`
  report-ID byte is stripped, exactly like hidapi does, so byte 0 of a reply is the bridge's length byte.

## Packet format

All values are hexadecimal. `seq` cycles `1..255` (never `0`) and is incremented before every request.

### Handshake (captured from OnScreen Control)

```
TX  0C 00 29 01 80 1A 06
RX  0C 00 29 00 <ASCII bridge version string>
```
The reply must start with `0C 00 29 00`. Wait **65 ms** after it before sending anything else.

### Native I2C write (carries one DDC/CI frame to slave `0x37`)

```
08 <seq> 29 03 <len> 00 03 37 <ddc payload>
```
`<len>` is the length of the DDC payload (7 for Set VCP).

### DDC/CI Set VCP Feature payload

```
<source> 84 03 <code> <value hi> <value lo> <checksum>
checksum = 6E xor source xor 84 xor 03 xor code xor hi xor lo
```
Source byte `0x50` is used for the LG vendor command `0xF4`; `0x51` is the standard DDC/CI source address.

### Native I2C read request (sent 65 ms after the write, same DDC payload appended)

```
08 <seq> 29 04 <back> 00 0B 37 <ddc payload>
back = 26 if source == 50 else 0B
```
The bridge answers with a report whose byte 1 is this request's `seq` and byte 2 is `29`; byte 3 is the bridge status
(`00` = I2C transaction completed). Up to **3** reports (500 ms timeout each) are examined; reports for other
sequence numbers (such as the acknowledgement of the preceding write) are skipped.

### Worked examples (verified byte-for-byte by `tests/protocol_test.cpp`)

| Action | DDC payload | Write request | Read request |
| --- | --- | --- | --- |
| DisplayPort (`0xF4 = 0x00D0`) | `50 84 03 F4 00 D0 9D` | `08 01 29 03 07 00 03 37 50 84 03 F4 00 D0 9D` | `08 02 29 04 26 00 0B 37 50 84 03 F4 00 D0 9D` |
| HDMI 2 (`0xF4 = 0x0091`) | `50 84 03 F4 00 91 DC` | `08 01 29 03 07 00 03 37 50 84 03 F4 00 91 DC` | `08 02 29 04 26 00 0B 37 50 84 03 F4 00 91 DC` |

## Complete exchange

```mermaid
sequenceDiagram
    participant H as Host (writeValueToDisplay.exe)
    participant B as UltraGear USB bridge
    H->>B: handshake  0C 00 29 01 80 1A 06
    B-->>H: 0C 00 29 00 version
    Note over H: wait 65 ms
    H->>B: I2C write  08 01 29 03 07 00 03 37 + Set VCP
    Note over H: wait 65 ms
    H->>B: I2C read request  08 02 29 04 26 00 0B 37 + Set VCP
    B-->>H: (ack of write, seq 01 - ignored)
    B-->>H: reply seq 02, status 00
    Note over H: exit 0 = bridge completed the transaction
```

## Important limitation: success does not prove the input changed

A status-`00` reply only means the bridge completed the I2C transaction. The standard input-select register (`0x60`)
is not a reliable read-back on this monitor, so the software **cannot confirm** the physical input. The utility and
tray app therefore log "command sent", never "switched". If no matching reply arrives the utility exits `3`
("sent, unacknowledged"); because Set VCP is idempotent the tray app simply retries.

## Command line

```cmd
writeValueToDisplay.exe --ultragear 0x00D0 0xF4 0x50        :: UltraGear -> DisplayPort
writeValueToDisplay.exe --ultragear 0x0091 0xF4 0x50        :: UltraGear -> HDMI 2
writeValueToDisplay.exe --ultragear 0x00D0 0xF4 0x50 --verbose   :: also print every TX/RX packet
writeValueToDisplay.exe --list-hid                           :: show the matching HID interface
```

Exit codes: `0` bridge acknowledged, `1` error (open/handshake/write/bridge status), `2` interface not found,
`3` request sent but never acknowledged.
