# LG Monitor Input Switch

Software-controlled monitor input switching—and optional automatic **software KVM** switching—for LG monitors on Windows where **ControlMyMonitor**, **Twinkle Tray**, and standard DDC/CI (`0x60`) tools fail.

> **Why standard tools don't work on many LG monitors:**
> 1. **Proprietary VCP & Source Address (LG UltraFine, UltraWide, older UltraGear):** Windows' built-in DDC/CI API hardcodes the I²C source address to `0x51` and standard tools send VCP `0x60`. Many LG monitors silently ignore `0x60` and instead require proprietary VCP **`0xF4`** with source address **`0x50`**.
> 2. **Video-Cable Input Blocking (LG UltraGear 32GQ850-B & similar):** Some LG monitors accept brightness (`0x10`) and power (`0xD6`) over DisplayPort/HDMI, but **ignore all input-switching commands (`0x60` and `0xF4`) over the GPU video cable**. This project's distinguishing contribution is a **reverse-engineered USB HID I²C bridge protocol** (captured from LG OnScreen Control) that tunnels `0xF4` commands over the monitor's USB-B/USB-C upstream port—no OnScreen Control installation required.

---

## Which Switching Method Should I Choose?

| Method | When to Use | Hardware / Setup Requirements |
| --- | --- | --- |
| **USB HID Mode (`--ultragear`)** | Your LG monitor ignores `0x60` and `0xF4` over DisplayPort/HDMI (e.g., **32GQ850-B**), or you don't have an NVIDIA GPU | Monitor's **USB-B or USB-C upstream cable** connected to your PC (`043E:9A8A` HID interface) |
| **NVAPI I²C Mode (`0xF4` + `0x50`)** | Your LG monitor ignores ControlMyMonitor / `0x60`, but accepts `0xF4` over the video cable (e.g., **LG UltraFine**, **27GP850-B**) | **NVIDIA GPU** with NVIDIA drivers (`nvapi64.dll`) and DDC/CI enabled in monitor OSD |
| **Standard DDC/CI Mode (`0x60`)** | Your monitor follows standard VESA DDC/CI | **NVIDIA GPU** with DDC/CI enabled in monitor OSD |

> **Tip:** Not sure which your monitor needs? Run `writeValueToDisplay.exe --list-hid` to check for the LG USB HID bridge, or test NVAPI `0xF4` `0x50` over your video cable.

---

## Monitor Compatibility

| Monitor Model | Status | Working Method | Common `0xF4` Input Codes (Source `0x50`) | Notes |
| --- | --- | --- | --- | --- |
| **LG UltraFine** | **Confirmed** | NVAPI I²C | `0x90` (HDMI 1), `0x91` (HDMI 2) | Standard `0x60` fails; `0xF4`/`0x50` works two-way while PC stays connected |
| **LG UltraGear 32GQ850-B** | **Confirmed** | **USB HID (`--ultragear`)** | `0xD0` (DisplayPort), `0x91` (HDMI 2) | GPU-cable DP `0x60` and `0xF4` are ignored in firmware; USB-B upstream required |
| **LG UltraGear 27GP850-B, 27GL850, 34GN850** | Externally Reported | NVAPI I²C / `ddcutil` | `0x90` (HDMI 1), `0x91` (HDMI 2), `0xD0` (DP) | Reported in upstream `NVapi-write-value-to-monitor` and `ddcutil` discussions |
| **LG 40WP95X, 38WN95C, 32UN880** | Externally Reported | NVAPI I²C / `ddcutil` | `0x90` (HDMI 1), `0xD0` (DP), `0xD1`/`0xD2` (USB-C) | Reported in `ddcutil#100` and community `lg-input-switch` scripts |
| **LG UltraGear 27GN950-B** | Externally Reported (HID interface) | Potentially USB HID | Untested with this tool | Exposes the same `043E:9A8A` "LG Monitor Controls" USB HID interface |
| **Other LG UltraGear / OnScreen Control monitors** | Potentially Compatible | USB HID or NVAPI I²C | `0x90`, `0x91`, `0xD0`, `0xD1` | Check `--list-hid` or test with [`diagnostics/test_hid_i2c.py`](diagnostics/test_hid_i2c.py) |

*Note: USB HID status `0x00` confirms that the monitor's USB bridge completed the I²C transaction, not that the monitor's physical input changed (register `0x60` is not a reliable readback on the 32GQ850-B). Always verify physical input changes visually.*

---

## Download & Requirements

* **OS:** Windows 10/11 (64-bit)
* **Privileges:** Runs as standard user (`asInvoker`), no admin rights or Visual C++ Redistributable required.
* **Download:** Grab `writeValueToDisplay.exe` (and `UltraFineSwitch.exe` if you want the automatic tray app) from the [`writeValueToDisplay-win64` artifact / Latest Release](https://github.com/Jaynik-S/nvAPI-i2c-writer/releases/latest).

---

## Quick Start (CLI)

### 1. Discover your displays

```cmd
writeValueToDisplay.exe --list      :: List NVIDIA displays (index, outputId, EDID model & serial)
writeValueToDisplay.exe --list-hid  :: List LG USB HID bridge interfaces (043E:9A8A, MI_00, FF00)
```

### 2. Switch inputs via NVAPI (LG UltraFine & compatible models)

Target by **EDID serial** (recommended—stays stable even if Windows/NVAPI reorders displays) or by **display index**:

```cmd
:: Switch monitor with EDID serial 505NTEPJD716 to HDMI 1 (0x90) or HDMI 2 (0x91)
writeValueToDisplay.exe --serial 505NTEPJD716 0x90 0xF4 0x50
writeValueToDisplay.exe --serial 505NTEPJD716 0x91 0xF4 0x50

:: Or target display index 0 (DisplayPort = 0xD0, HDMI 1 = 0x90)
writeValueToDisplay.exe 0 0xD0 0xF4 0x50
```

### 3. Switch inputs via USB HID (LG UltraGear 32GQ850-B)

Requires the monitor's USB-B/USB-C upstream port connected to your PC (`0x50` is the default source byte in `--ultragear` mode):

```cmd
writeValueToDisplay.exe --ultragear 0x00D0 0xF4 0x50   :: Switch to DisplayPort
writeValueToDisplay.exe --ultragear 0x0091 0xF4 0x50   :: Switch to HDMI 2
```

Add `--verbose` to inspect raw TX/RX HID packets. Standard DDC/CI commands also work via NVAPI (e.g., `writeValueToDisplay.exe 0 0x32 0x10` sets brightness to 50%, `writeValueToDisplay.exe 0 0x11 0x60` switches standard VCP `0x60`).

### 4. Keyboard shortcuts / `.bat` scripts

Bind a `.bat` file to a desktop shortcut or AutoHotkey hotkey for one-keypress switching:

```bat
@echo off
"%~dp0writeValueToDisplay.exe" --ultragear 0x00D0 0xF4 0x50
if errorlevel 1 pause
```

*(Note: All numeric values except `display_index` are parsed as hexadecimal. See `--help` for all flags and exit codes `0`–`4`.)*

---

## Optional: Automatic Multi-Monitor Switching (Software KVM)

If you use a **USB peripheral switch** (such as a UGREEN USB switch) to share your keyboard and mouse between a desktop PC and a laptop, **`UltraFineSwitch.exe`** can automatically switch both monitors whenever you press the switch button:

| USB Switch State (Keyboard on Desktop) | LG UltraGear 32GQ850-B (USB HID) | LG UltraFine (NVAPI I²C) |
| --- | --- | --- |
| **Connected** (Desktop active) | DisplayPort (`0xF4 = 0x00D0`, `0x50`) | HDMI 1 (`0xF4 = 0x0090`, `0x50`) |
| **Disconnected** (Laptop active) | HDMI 2 (`0xF4 = 0x0091`, `0x50`) | HDMI 2 (`0xF4 = 0x0091`, `0x50`) |

1. Place `UltraFineSwitch.exe` and `writeValueToDisplay.exe` in the same folder.
2. Connect the UltraGear's USB-B upstream cable to the desktop PC.
3. Run `UltraFineSwitch.exe` (optionally pin it to your taskbar). Right-click the tray icon to switch manually, open `UltraFineSwitch.log`, or exit.
4. To customize the tracked USB device (`KeyboardVidPid`), monitor EDID serial (`UltraFineSerial`), or input hex codes, edit the constants at the top of [`UltraFineSwitch.cs`](UltraFineSwitch.cs) and rebuild with `.\build-tray.ps1` (no SDK needed).

See [**docs/auto-switch-workflow.md**](docs/auto-switch-workflow.md) for the event-driven `WM_DEVICECHANGE` architecture, debouncing, parallel retry logic, and troubleshooting.

---

## Deep-Dive Documentation & Diagnostics

* [**USB HID I²C Bridge Protocol**](docs/ultragear-hid-protocol.md) — Reverse-engineered `043E:9A8A` handshake, 65-byte report layout, I²C framing, checksums, and timing.
* [**Auto-Switch Software KVM Workflow**](docs/auto-switch-workflow.md) — Tray app state machine, exit codes, and configuration guide.
* [**`diagnostics/test_hid_i2c.py`**](diagnostics/test_hid_i2c.py) — Standalone Python (`hidapi`) reference and diagnostic script for probing LG HID interfaces.

---

## Safety Notes

* **Cannot overwrite monitor EDID:** The 7-bit I²C slave address is hardcoded to **`0x37`** (`0x6E` write address, `bIsDDCPort = TRUE`), targeting only the DDC/CI control channel. Passing `0x50` sets the DDC/CI source-address byte in the packet and **does not** write to the monitor's EDID EEPROM (slave address `0x50`).
* **Verify your display first:** Run `--list` and test with a harmless command (such as brightness `0x10`) before sending vendor-specific codes (`0xE0..0xFF`).
* **OSD lockup recovery:** Sending unsupported vendor codes can occasionally cause a monitor's OSD to freeze until you power-cycle the monitor.

---

## Building from Source

* **GitHub Actions:** [`.github/workflows/build.yml`](.github/workflows/build.yml) compiles `writeValueToDisplay.exe`, runs protocol unit tests (`tests/protocol_test.cpp`), runs CLI smoke tests, and builds `UltraFineSwitch.exe`.
* **Local C++ Build (x64 Native Tools Command Prompt for VS):**
  ```cmd
  git clone https://github.com/NVIDIA/nvapi.git nvapi
  cl.exe /nologo /std:c++17 /O2 /EHsc /GS /sdl /W4 /WX /external:I nvapi /external:W0 writeValueToDisplay.cpp lg_hid.cpp /Fe:writeValueToDisplay.exe /link /LIBPATH:nvapi\amd64 /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
  ```
* **Local Tray App Build (PowerShell):**
  ```powershell
  .\build-tray.ps1
  ```

---

## Attribution & Licensing

* **Original NVAPI Foundation:** Forked from [kaleb422/NVapi-write-value-to-monitor](https://github.com/kaleb422/NVapi-write-value-to-monitor), which pioneered bypassing Windows' hardcoded `0x51` DDC/CI source address via `NvAPI_I2CWrite`.
* **LG `0xF4` / `0x50` Research:** Built upon the community findings in [rockowitz/ddcutil#100](https://github.com/rockowitz/ddcutil/issues/100).
* **USB HID I²C Bridge:** Reverse-engineered and implemented in this project for LG monitors that block input switching over DisplayPort/HDMI.
* **Dependencies & License:** Uses the official [NVIDIA/nvapi](https://github.com/NVIDIA/nvapi) SDK and Windows `hid.lib` / `setupapi.lib`. No separate `LICENSE` file is included in the upstream repository; please retain attribution to the original authors and referenced research when reusing or redistributing.
