# Automatic Multi-Monitor Switching (Software KVM Workflow)

`UltraFineSwitch.exe` turns a standard USB peripheral switch (such as a UGREEN USB 3.0/2.0 switch) into a **software KVM** for monitors that cannot share a hardware KVM or do not support auto-input detection.

When you press the physical button on your USB switch, your keyboard/mouse moves between your desktop PC and your laptop. `UltraFineSwitch.exe` detects that USB device arriving or leaving on the desktop PC and automatically switches your monitors to match.

## Switching Workflow

```mermaid
flowchart LR
    A[USB switch pressed] --> B[Windows WM_DEVICECHANGE]
    B --> C["Debounce (500 ms)"]
    C --> D[Single serialized worker thread]
    D --> E{"Tracked USB device present?<br/>(changed since last check)"}
    E -- No --> Z[No action]
    E -- Yes --> F["UltraGear: --ultragear <value><br/>(USB HID, up to 3 attempts)"]
    E -- Yes --> G["UltraFine: --serial <edid> <value><br/>(NVAPI I2C, up to 3 attempts)"]
```

## Architecture & Reliability Design

* **Event-driven detection (`WM_DEVICECHANGE`):** A hidden `NativeWindow` listens for `DBT_DEVNODES_CHANGED`, `DBT_DEVICEARRIVAL`, and `DBT_DEVICEREMOVECOMPLETE` broadcasts.
* **Debouncing (500 ms):** Pressing a USB switch generates a burst of PnP events as composite devices and hubs disconnect/reconnect. A 500 ms debounce timer coalesces the burst before checking `Win32_PnPEntity` (ignoring `MI_` child interfaces).
* **Sleep/Resume & Safety Poll:** A 3000 ms delay after `PowerModes.Resume` lets USB devices re-enumerate after sleep. A 15-second safety poll acts only as a fallback reconciliation check.
* **Serialized Worker & Parallel Monitor Execution:** All automatic and manual switches go through a single `BlockingCollection` worker queue so events never overlap. Within each switch, the NVAPI monitor (UltraFine) and USB HID monitor (UltraGear) run on separate threads with up to **3 attempts** (700 ms backoff) and a 15-second process timeout—so a disconnected or unresponsive monitor never blocks the other.
* **Stable EDID Serial Matching:** The UltraFine is targeted with `--serial <EDID_SERIAL>` rather than a volatile NVAPI display index. It only falls back to the configured `UltraFineFallbackIndex` if `writeValueToDisplay.exe` exits with code `4` (no readable EDID on any display).
* **Honest Logging (`UltraFineSwitch.log`):** Logs are written next to the executable (auto-rotated at 256 KB) and report `"command sent"` rather than `"switched"`, because the UltraGear's input register cannot be reliably read back.

## CLI Exit Codes Used by the Tray App

| Exit Code | Meaning |
| --- | --- |
| `0` | Command sent and acknowledged (NVAPI `NvAPI_I2CWrite` OK or USB HID bridge status `0x00`) |
| `1` | Argument error, NVAPI/I2C error, or USB HID open/handshake/write/bridge error |
| `2` | Target display serial or UltraGear USB HID interface (`043E:9A8A`, `MI_00`, `FF00`) not found |
| `3` | UltraGear USB HID request sent, but bridge did not acknowledge within 3 read attempts |
| `4` | `--serial` could not read an EDID from any active display (triggers fallback index in tray app) |

## Configuration

All user-specific settings are constants at the top of [`UltraFineSwitch.cs`](../UltraFineSwitch.cs):

* `KeyboardVidPid` — USB VID/PID of a device plugged into your USB switch (e.g., `"VID_05AC&PID_024F"`). Find yours in Device Manager → *Details* → *Hardware Ids*.
* `UltraFineSerial` — EDID serial of your NVAPI-controlled monitor (found via `writeValueToDisplay.exe --list`).
* `DesktopUltraGear` / `LaptopUltraGear` / `DesktopUltraFine` / `LaptopUltraFine` — Hex input values for `0xF4` (e.g., `0x00D0` DisplayPort, `0x0090` HDMI 1, `0x0091` HDMI 2).

After editing, rebuild with:

```powershell
.\build-tray.ps1
```

No Visual Studio or .NET SDK is required; `build-tray.ps1` uses the built-in Windows .NET Framework C# compiler (`csc.exe`).
