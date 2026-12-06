# nvAPI-i2c-writer

Send DDC/CI VCP or vendor-specific commands to an NVIDIA-attached monitor over I2C using the NVIDIA NVAPI (`NvAPI_I2CWrite`).

### History

Forked from [kaleb422/NVapi-write-value-to-monitor](https://github.com/kaleb422/NVapi-write-value-to-monitor), originally created when standard Windows DDC/CI tools (such as ControlMyMonitor) could not switch inputs on certain LG monitors that require a non-standard source address byte (`0x50` instead of `0x51`, see [rockowitz/ddcutil#100](https://github.com/rockowitz/ddcutil/issues/100)).

This fork fixes memory-safety and argument-parsing bugs, adds `--list` for accurate NVAPI display index discovery, supports 16-bit VCP values, and ships reproducible CI-built Windows x64 binaries via GitHub Releases.

## Requirements

* **OS**: Windows (64-bit)
* **GPU**: NVIDIA graphics card with NVIDIA drivers installed (`nvapi64.dll`)
* **Monitor**: DDC/CI enabled in the monitor's OSD settings
* **No admin privileges or Visual C++ Redistributable required** (the release binary is statically linked and runs as `asInvoker`)

## Download

1. Download `writeValueToDisplay.exe` (and optionally `SHA256SUMS.txt`) from the [Latest Release](https://github.com/Jaynik-S/nvAPI-i2c-writer/releases/latest).
2. *(Optional)* Verify the binary's SHA-256 hash in PowerShell before running it:
   ```powershell
   Get-FileHash .\writeValueToDisplay.exe -Algorithm SHA256
   ```
   Compare the output against `SHA256SUMS.txt` on the release page.

## Usage

### 1. List active NVIDIA displays

Run `--list` (or `-l`) to find the exact NVAPI `display_index` for each connected monitor (NVAPI's display ordering can differ from Windows Display Settings or `mstsc.exe /l`):

```cmd
writeValueToDisplay.exe --list
```

Example output:

```text
0: \\.\DISPLAY1 (outputId=0x00000001)
1: \\.\DISPLAY2 (outputId=0x00000002)
```

### 2. Show help

```cmd
writeValueToDisplay.exe --help
```

### 3. Write a value to a display

```cmd
writeValueToDisplay.exe <display_index> <input_value> <command_code> [register_address]
```

| Argument / Flag | Format | Description |
| --------------- | ------ | ----------- |
| `--list`, `-l` | Flag | List active NVIDIA displays with their NVAPI `display_index` and `outputId` |
| `--help`, `-h` | Flag | Print usage information and exit `0` |
| `display_index` | Decimal (`>= 0`) | NVAPI display index from `--list` (typically `0` for the first screen) |
| `input_value` | Hex (`0x00..0xFFFF`) | Value to write (sent as 16-bit big-endian `SH`/`SL`; 8-bit values send `SH=0x00`) |
| `command_code` | Hex (`0x00..0xFF`) | VCP code or vendor-specific command code |
| `register_address` | Hex (`0x00..0xFF`) | Optional DDC/CI source address byte (default: `0x51`) |

**Parsing & exit code behavior:**

* `input_value`, `command_code`, and `register_address` are always parsed as **hexadecimal** (with or without a `0x` prefix; e.g., `50` is parsed as `0x50` = 80, not decimal 50).
* Invalid, negative, or out-of-range arguments are rejected immediately with a descriptive error on `stderr` and exit code `1`.
* Exits with code `0` on success and `1` on any argument, NVAPI, or I2C failure — safe to check with `ERRORLEVEL` in `.bat` / PowerShell scripts.

## Examples

### Standard VCP commands (default source address `0x51`)

Set display `0` brightness to 50% (`0x32` = 50) using standard VCP code `0x10`:

```cmd
writeValueToDisplay.exe 0 0x32 0x10
```

Switch display `0` input to HDMI 1 (`0x11`) on monitors supporting standard VCP code `0x60`:

```cmd
writeValueToDisplay.exe 0 0x11 0x60
```

### LG UltraGear monitors (vendor VCP `0xF4`, source address `0x50`)

Tested on LG UltraGear models (such as 27GP850-B) where standard VCP `0x60` is unsupported. Your mileage may vary on other monitors — **use at your own risk**.

Switch display `0` to **HDMI 1**:

```cmd
writeValueToDisplay.exe 0 0x90 0xF4 0x50
```

Switch display `0` to **DisplayPort**:

```cmd
writeValueToDisplay.exe 0 0xD0 0xF4 0x50
```

### Scripting / Shortcut Example

You can save a `.bat` file (or bind it to a desktop shortcut / AutoHotkey hotkey) to toggle inputs with a single keypress:

```bat
@echo off
"%~dp0writeValueToDisplay.exe" 0 0xD0 0xF4 0x50
if errorlevel 1 pause
```

## UltraFine USB Auto-Switch (tray app)

`UltraFineSwitch.exe` is a small tray app that switches an LG UltraFine monitor between two computers in sync with a USB peripheral switch (e.g. UGREEN). It watches for a USB device (default `VID_05AC&PID_024F`, a keyboard): when it disconnects the monitor goes to HDMI 2 (`0x91`), when it reconnects it goes to HDMI 1 (`0x90`), via `writeValueToDisplay.exe 1 <value> 0xF4 0x50`.

1. Build it (no SDK needed, uses the built-in .NET Framework compiler): `.\build-tray.ps1`
2. Put `UltraFineSwitch.exe` next to `writeValueToDisplay.exe` and run it. A tray icon appears; right-click it to switch manually, open the log, or exit.
3. Optional: right-click the exe and choose **Pin to taskbar**.

Activity and `writeValueToDisplay.exe` exit codes are logged to `UltraFineSwitch.log` next to the exe. To change the device or display index/input values, edit [UltraFineSwitch.cs](UltraFineSwitch.cs) and rebuild.
## Safety Notes

* **Cannot overwrite monitor EDID**: The 7-bit I2C slave address is hardcoded to **`0x37`** (`0x6E` write address, `bIsDDCPort = TRUE`), targeting only the monitor's DDC/CI control channel. Passing `0x50` as `register_address` sets the DDC/CI source-address byte in the packet and **does not** write to the monitor's EDID EEPROM (slave address `0x50`).
* **Verify your index first**: Always run `--list` and test with a harmless VCP command (such as brightness `0x10`) before sending vendor-specific codes (`0xE0..0xFF`).
* **OSD lockup recovery**: Sending unsupported vendor codes can occasionally cause a monitor's OSD to stop responding until you unplug and replug the monitor's power cable.

## Building from Source

### GitHub Actions (Reproducible Build)

The [Build Windows x64](.github/workflows/build.yml) workflow compiles `writeValueToDisplay.exe` on `windows-latest` using MSVC (`/std:c++17 /O2 /EHsc /GS /sdl /W4 /WX`) and the official [NVIDIA/nvapi](https://github.com/NVIDIA/nvapi) SDK, runs CLI validation smoke tests, prints the SHA-256 hash, and uploads `writeValueToDisplay-win64` as a build artifact.

### Local Build (Windows x64, MSVC)

1. Clone the official NVIDIA NVAPI SDK:
   ```cmd
   git clone https://github.com/NVIDIA/nvapi.git nvapi
   ```
2. Open an **x64 Native Tools Command Prompt for VS** and compile:
   ```cmd
   cl.exe /nologo /std:c++17 /O2 /EHsc /GS /sdl /W4 /WX /external:I nvapi /external:W0 writeValueToDisplay.cpp /Fe:writeValueToDisplay.exe /link /LIBPATH:nvapi\amd64 /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
   ```