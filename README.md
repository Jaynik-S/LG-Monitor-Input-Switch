# nvAPI-i2c-writer

Send DDC/CI VCP or vendor-specific commands to an NVIDIA-attached monitor over I2C using the NVIDIA NVAPI (`NvAPI_I2CWrite`).

### History

Forked from [kaleb422/NVapi-write-value-to-monitor](https://github.com/kaleb422/NVapi-write-value-to-monitor), originally created when standard Windows DDC/CI tools (such as ControlMyMonitor) could not switch inputs on certain LG monitors that require a non-standard source address byte (`0x50` instead of `0x51`, see [rockowitz/ddcutil#100](https://github.com/rockowitz/ddcutil/issues/100)).

This fork fixes memory-safety and argument-parsing bugs, adds `--list` for accurate NVAPI display index discovery, supports 16-bit VCP values, removes the stale prebuilt binary, and provides a reproducible GitHub Actions Windows x64 build.

## Usage

### List active NVIDIA displays

Use `--list` (or `-l`) to see the exact NVAPI `display_index` for each connected display (NVAPI ordering can differ from Windows / `mstsc.exe /l`):

```cmd
writeValueToDisplay.exe --list
```

### Write a value to a display

```cmd
writeValueToDisplay.exe <display_index> <input_value> <command_code> [register_address]
```

| Argument | Format | Description |
| -------- | ------ | ----------- |
| `display_index` | Decimal (`>= 0`) | NVAPI display index from `--list` (typically `0` for the first screen) |
| `input_value` | Hex (`0x00..0xFFFF`) | Value to write (sent as 16-bit big-endian `SH`/`SL`; 8-bit values send `SH=0x00`) |
| `command_code` | Hex (`0x00..0xFF`) | VCP code or vendor-specific command code |
| `register_address` | Hex (`0x00..0xFF`) | Optional DDC/CI source address byte (default: `0x51`) |

> **Note:** `input_value`, `command_code`, and `register_address` are always parsed as **hexadecimal** (with or without a `0x` prefix). Invalid or out-of-range arguments are rejected with exit code `1`.

### Examples

Set display `0` brightness to 50% (`0x32` = 50) using standard VCP code `0x10`:

```cmd
writeValueToDisplay.exe 0 0x32 0x10
```

Switch display `0` input to HDMI 1 (`0x11`) using standard VCP code `0x60`:

```cmd
writeValueToDisplay.exe 0 0x11 0x60
```

#### LG UltraGear (non-standard VCP code `0xF4`, source address `0x50`)

Tested on LG UltraGear models (such as 27GP850-B) where standard VCP `0x60` is unsupported. Your mileage may vary on other monitors — **use at your own risk**.

Switch display `0` to HDMI 1:

```cmd
writeValueToDisplay.exe 0 0x90 0xF4 0x50
```

Switch display `0` to DisplayPort:

```cmd
writeValueToDisplay.exe 0 0xD0 0xF4 0x50
```

## Safety Notes

* The 7-bit I2C slave address is hardcoded to **`0x37`** (`0x6E` write address, `bIsDDCPort = TRUE`), which targets only the monitor's DDC/CI control channel. Passing `0x50` as `register_address` sets the DDC/CI source-address byte in the packet and **does not** write to the monitor's EDID EEPROM (slave address `0x50`).
* Always run `--list` and test with a harmless VCP command (such as brightness `0x10`) before sending vendor-specific codes (`0xE0..0xFF`).
* Sending unsupported vendor codes can occasionally freeze a monitor's OSD until the monitor is power-cycled.

## Building

### GitHub Actions (Reproducible Build)

The [Build Windows x64](.github/workflows/build.yml) workflow compiles `writeValueToDisplay.exe` on `windows-latest` using MSVC and the official [NVIDIA/nvapi](https://github.com/NVIDIA/nvapi) SDK, runs CLI validation smoke tests, prints the SHA-256 hash, and uploads `writeValueToDisplay-win64` as a build artifact.

### Local Build (Windows x64, MSVC)

1. Clone the official NVIDIA NVAPI SDK:
   ```cmd
   git clone https://github.com/NVIDIA/nvapi.git nvapi
   ```
2. Open an **x64 Native Tools Command Prompt for VS** and compile:
   ```cmd
   cl.exe /nologo /std:c++17 /O2 /EHsc /GS /sdl /W4 /WX /external:I nvapi /external:W0 writeValueToDisplay.cpp /Fe:writeValueToDisplay.exe /link /LIBPATH:nvapi\amd64 /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
   ```
