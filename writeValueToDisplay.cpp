#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "lg_hid.h"
#include "nvapi.h"

#pragma comment(lib, "nvapi64.lib")

namespace {

// Process exit codes. The tray app relies on these to decide whether to retry.
constexpr int kExitOk = 0;
constexpr int kExitError = 1;          // bad arguments, NVAPI/I2C/HID failure
constexpr int kExitNotFound = 2;       // requested display / HID interface is not present
constexpr int kExitUnconfirmed = 3;    // UltraGear request sent, but the bridge never acknowledged it
constexpr int kExitNoEdid = 4;         // --serial: no display exposed a readable EDID (caller may fall back to an index)

constexpr unsigned int kMaxDisplays = NVAPI_MAX_PHYSICAL_GPUS * NVAPI_MAX_DISPLAY_HEADS;

struct NvApiGuard {
    bool initialized = false;

    NvAPI_Status init() {
        NvAPI_Status status = NvAPI_Initialize();
        initialized = (status == NVAPI_OK);
        return status;
    }

    ~NvApiGuard() {
        if (initialized) {
            NvAPI_Unload();
        }
    }
};

void PrintUsage(FILE* stream) {
    fprintf(stream, "Usage:\n");
    fprintf(stream, "  writeValueToDisplay.exe --list\n");
    fprintf(stream, "  writeValueToDisplay.exe --list-hid\n");
    fprintf(stream, "  writeValueToDisplay.exe <display_index> <input_value> <command_code> [register_address]\n");
    fprintf(stream, "  writeValueToDisplay.exe --serial <edid_serial> <input_value> <command_code> [register_address]\n");
    fprintf(stream, "  writeValueToDisplay.exe --ultragear <input_value> <command_code> [register_address] [--verbose]\n\n");
    fprintf(stream, "Arguments:\n");
    fprintf(stream, "  --list, -l        List active NVIDIA displays with index, EDID name and EDID serial\n");
    fprintf(stream, "  --list-hid        List LG UltraGear USB HID bridge interfaces (VID 043E, PID 9A8A, MI_00)\n");
    fprintf(stream, "  --help, -h        Show this help message\n");
    fprintf(stream, "  --serial <text>   Select the NVIDIA display by its EDID serial string instead of an index\n");
    fprintf(stream, "  --ultragear       Send the command to the LG UltraGear 32GQ850-B over USB HID (no NVIDIA needed)\n");
    fprintf(stream, "  --verbose         With --ultragear: print every HID packet sent and received\n");
    fprintf(stream, "  display_index     Non-negative decimal NVAPI display index (use --list to check)\n");
    fprintf(stream, "  input_value       Hexadecimal value to write (0x00..0xFFFF)\n");
    fprintf(stream, "  command_code      Hexadecimal VCP or vendor command code (0x00..0xFF)\n");
    fprintf(stream, "  register_address  Hexadecimal DDC/CI source address byte (0x00..0xFF, default 0x51)\n\n");
    fprintf(stream, "Exit codes: 0 ok, 1 error, 2 display/HID interface not found, 3 UltraGear request unacknowledged,\n");
    fprintf(stream, "            4 --serial could not read any display EDID\n");
}

bool ParseDisplayIndex(const char* text, unsigned int* outIndex) {
    if (text == NULL || outIndex == NULL || text[0] == '\0') {
        return false;
    }
    if (!isdigit(static_cast<unsigned char>(text[0]))) {
        return false;
    }

    errno = 0;
    char* endPtr = NULL;
    unsigned long value = strtoul(text, &endPtr, 10);
    if (errno != 0 || endPtr == text || *endPtr != '\0' || value > UINT_MAX) {
        return false;
    }

    *outIndex = static_cast<unsigned int>(value);
    return true;
}

bool ParseHexUint(const char* text, unsigned long maxValue, unsigned long* outValue) {
    if (text == NULL || outValue == NULL || text[0] == '\0') {
        return false;
    }

    const char* digits = text;
    if (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
        digits += 2;
    }
    if (digits[0] == '\0' || !isxdigit(static_cast<unsigned char>(digits[0]))) {
        return false;
    }

    errno = 0;
    char* endPtr = NULL;
    unsigned long value = strtoul(digits, &endPtr, 16);
    if (errno != 0 || endPtr == digits || *endPtr != '\0' || value > maxValue) {
        return false;
    }

    *outValue = value;
    return true;
}

bool EnumerateDisplays(NvDisplayHandle* handles, unsigned int maxDisplays, unsigned int* outCount) {
    unsigned int count = 0;
    for (unsigned int i = 0; i < maxDisplays; ++i) {
        NvAPI_Status status = NvAPI_EnumNvidiaDisplayHandle(i, &handles[i]);
        if (status == NVAPI_END_ENUMERATION) {
            break;
        }
        if (status != NVAPI_OK) {
            fprintf(stderr, "NvAPI_EnumNvidiaDisplayHandle() failed with status %d\n", status);
            return false;
        }
        ++count;
    }

    *outCount = count;
    return true;
}

// --- EDID based display identification -------------------------------------------------------

struct EdidInfo {
    bool valid = false;
    std::string name;     // descriptor 0xFC (monitor name)
    std::string serial;   // descriptor 0xFF (serial number string)
    char manufacturer[4] = { 0, 0, 0, 0 };
    unsigned int productCode = 0;
};

// EDID text descriptors hold up to 13 ASCII characters, terminated by 0x0A and padded with spaces.
std::string ReadDescriptorText(const NvU8* descriptor) {
    std::string text;
    for (int i = 5; i < 18; ++i) {
        const NvU8 c = descriptor[i];
        if (c == 0x0A || c == 0x00) {
            break;
        }
        text.push_back(static_cast<char>(c));
    }
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    return text;
}

bool ReadEdidInfo(NvPhysicalGpuHandle gpu, NvU32 outputId, EdidInfo* info) {
    NV_EDID edid = { 0 };
    edid.version = NV_EDID_VER;
    edid.offset = 0;
    if (NvAPI_GPU_GetEDID(gpu, outputId, &edid) != NVAPI_OK || edid.sizeofEDID < 128) {
        return false;
    }

    static const NvU8 kHeader[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    if (memcmp(edid.EDID_Data, kHeader, sizeof(kHeader)) != 0) {
        return false;
    }

    const unsigned int mfg = (static_cast<unsigned int>(edid.EDID_Data[8]) << 8) | edid.EDID_Data[9];
    info->manufacturer[0] = static_cast<char>('@' + ((mfg >> 10) & 0x1F));
    info->manufacturer[1] = static_cast<char>('@' + ((mfg >> 5) & 0x1F));
    info->manufacturer[2] = static_cast<char>('@' + (mfg & 0x1F));
    info->productCode = static_cast<unsigned int>(edid.EDID_Data[10]) | (static_cast<unsigned int>(edid.EDID_Data[11]) << 8);

    // Four 18-byte descriptor blocks start at offset 54; text descriptors begin with 00 00 00 <tag>.
    for (int block = 0; block < 4; ++block) {
        const NvU8* d = edid.EDID_Data + 54 + block * 18;
        if (d[0] != 0 || d[1] != 0 || d[2] != 0) {
            continue;
        }
        if (d[3] == 0xFC) {
            info->name = ReadDescriptorText(d);
        } else if (d[3] == 0xFF) {
            info->serial = ReadDescriptorText(d);
        }
    }

    info->valid = true;
    return true;
}

bool GetDisplayTarget(NvDisplayHandle display, NvPhysicalGpuHandle* gpu, NvU32* outputId) {
    NvPhysicalGpuHandle gpus[NVAPI_MAX_PHYSICAL_GPUS] = { 0 };
    NvU32 gpuCount = 0;
    NvAPI_Status status = NvAPI_GetPhysicalGPUsFromDisplay(display, gpus, &gpuCount);
    if (status != NVAPI_OK || gpuCount == 0) {
        fprintf(stderr, "NvAPI_GetPhysicalGPUsFromDisplay() failed with status %d (gpuCount=%u)\n", status, gpuCount);
        return false;
    }
    status = NvAPI_GetAssociatedDisplayOutputId(display, outputId);
    if (status != NVAPI_OK) {
        fprintf(stderr, "NvAPI_GetAssociatedDisplayOutputId() failed with status %d\n", status);
        return false;
    }
    *gpu = gpus[0];
    return true;
}

int ListDisplays() {
    NvApiGuard nvapi;
    NvAPI_Status status = nvapi.init();
    if (status != NVAPI_OK) {
        fprintf(stderr, "NvAPI_Initialize() failed with status %d\n", status);
        return kExitError;
    }

    NvDisplayHandle handles[kMaxDisplays] = { 0 };
    unsigned int displayCount = 0;
    if (!EnumerateDisplays(handles, kMaxDisplays, &displayCount)) {
        return kExitError;
    }

    if (displayCount == 0) {
        printf("No NVIDIA displays found.\n");
        return kExitOk;
    }

    for (unsigned int i = 0; i < displayCount; ++i) {
        NvAPI_ShortString displayName = { 0 };
        const char* nameStr = "<unknown>";
        if (NvAPI_GetAssociatedNvidiaDisplayName(handles[i], displayName) == NVAPI_OK && displayName[0] != '\0') {
            nameStr = displayName;
        }

        NvU32 outputId = 0;
        if (NvAPI_GetAssociatedDisplayOutputId(handles[i], &outputId) == NVAPI_OK) {
            printf("%u: %s (outputId=0x%08X)", i, nameStr, static_cast<unsigned int>(outputId));

            NvPhysicalGpuHandle gpu = { 0 };
            NvU32 ignored = 0;
            EdidInfo edid;
            if (GetDisplayTarget(handles[i], &gpu, &ignored) && ReadEdidInfo(gpu, outputId, &edid)) {
                printf(" model=\"%s\" serial=\"%s\" edid=%s-%04X", edid.name.c_str(), edid.serial.c_str(),
                       edid.manufacturer, edid.productCode);
            }
            printf("\n");
        } else {
            printf("%u: %s (outputId=<unavailable>)\n", i, nameStr);
        }
    }

    return kExitOk;
}

enum class SerialLookup { Found, NotFound, NoEdidReadable, Ambiguous };

// Looks for the one display whose EDID serial equals `serial` (case-insensitive).
SerialLookup FindDisplayBySerial(NvDisplayHandle* handles, unsigned int count, const char* serial, unsigned int* outIndex) {
    bool found = false;
    bool anyEdid = false;
    for (unsigned int i = 0; i < count; ++i) {
        NvPhysicalGpuHandle gpu = { 0 };
        NvU32 outputId = 0;
        EdidInfo edid;
        if (!GetDisplayTarget(handles[i], &gpu, &outputId) || !ReadEdidInfo(gpu, outputId, &edid)) {
            continue;
        }
        anyEdid = true;
        if (_stricmp(edid.serial.c_str(), serial) == 0) {
            if (found) {
                return SerialLookup::Ambiguous;
            }
            *outIndex = i;
            found = true;
        }
    }
    if (found) {
        return SerialLookup::Found;
    }
    return anyEdid ? SerialLookup::NotFound : SerialLookup::NoEdidReadable;
}

int RunUltraGear(unsigned long value, unsigned long code, unsigned long source, bool verbose) {
    const lg::HidResult result = lg::SetVcp(
        static_cast<uint8_t>(code), static_cast<uint16_t>(value), static_cast<uint8_t>(source), verbose);
    switch (result) {
        case lg::HidResult::Ok:
            // The bridge completed the I2C transaction. This does not prove the input changed.
            printf("UltraGear: sent 0x%02lX=0x%04lX (source 0x%02lX), bridge acknowledged.\n", code, value, source);
            return kExitOk;
        case lg::HidResult::DeviceNotFound:
            fprintf(stderr, "UltraGear: %s.\n", lg::ToString(result));
            return kExitNotFound;
        case lg::HidResult::NoAck:
            fprintf(stderr, "UltraGear: %s. Verify the monitor input manually.\n", lg::ToString(result));
            return kExitUnconfirmed;
        default:
            fprintf(stderr, "UltraGear: %s.\n", lg::ToString(result));
            return kExitError;
    }
}

}  // namespace

BOOL CalculateI2cChecksum(const NV_I2C_INFO& i2cInfo);
BOOL WriteValueToMonitor(
    NvPhysicalGpuHandle hPhysicalGpu,
    NvU32 displayId,
    uint16_t input_value,
    BYTE command_code,
    BYTE register_address);

int main(int argc, char* argv[]) {
    // Collect arguments (without the program name); --verbose is accepted anywhere.
    std::vector<std::string> args;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
        } else {
            args.push_back(argv[i]);
        }
    }

    if (args.size() == 1) {
        if (args[0] == "--help" || args[0] == "-h") {
            PrintUsage(stdout);
            return kExitOk;
        }
        if (args[0] == "--list" || args[0] == "-l") {
            return ListDisplays();
        }
        if (args[0] == "--list-hid") {
            const int count = lg::ListBridgeDevices();
            if (count == 0) {
                printf("No UltraGear HID bridge interface found.\n");
                return kExitNotFound;
            }
            return kExitOk;
        }
    }

    // Selector: --ultragear (HID), --serial <text> (NVAPI by EDID serial) or a positional display index.
    enum class Mode { Index, Serial, UltraGear } mode = Mode::Index;
    size_t first = 0;  // position of <input_value> within args
    if (!args.empty() && args[0] == "--ultragear") {
        mode = Mode::UltraGear;
        first = 1;
    } else if (!args.empty() && args[0] == "--serial") {
        mode = Mode::Serial;
        first = 2;
    }

    const size_t positional = (mode == Mode::Index) ? 1 : 0;  // the display_index slot
    const size_t expected = first + positional + 2;           // value + command_code
    if (args.size() != expected && args.size() != expected + 1) {
        fprintf(stderr, "Error: incorrect number of arguments.\n\n");
        PrintUsage(stderr);
        return kExitError;
    }
    if (mode == Mode::Serial && args[1].empty()) {
        fprintf(stderr, "Error: --serial requires a non-empty EDID serial string.\n");
        return kExitError;
    }

    unsigned int display_index = 0;
    unsigned long parsed_input = 0;
    unsigned long parsed_command = 0;
    unsigned long parsed_register = (mode == Mode::UltraGear) ? 0x50 : 0x51;

    size_t cursor = first;
    if (mode == Mode::Index) {
        if (!ParseDisplayIndex(args[cursor].c_str(), &display_index)) {
            fprintf(stderr, "Error: invalid display_index '%s' (expected a non-negative decimal integer).\n", args[cursor].c_str());
            return kExitError;
        }
        ++cursor;
    }
    if (!ParseHexUint(args[cursor].c_str(), 0xFFFF, &parsed_input)) {
        fprintf(stderr, "Error: invalid input_value '%s' (expected hex 0x00..0xFFFF).\n", args[cursor].c_str());
        return kExitError;
    }
    ++cursor;
    if (!ParseHexUint(args[cursor].c_str(), 0xFF, &parsed_command)) {
        fprintf(stderr, "Error: invalid command_code '%s' (expected hex 0x00..0xFF).\n", args[cursor].c_str());
        return kExitError;
    }
    ++cursor;
    if (cursor < args.size() && !ParseHexUint(args[cursor].c_str(), 0xFF, &parsed_register)) {
        fprintf(stderr, "Error: invalid register_address '%s' (expected hex 0x00..0xFF).\n", args[cursor].c_str());
        return kExitError;
    }

    if (mode == Mode::UltraGear) {
        return RunUltraGear(parsed_input, parsed_command, parsed_register, verbose);
    }

    const uint16_t input_value = static_cast<uint16_t>(parsed_input);
    const BYTE command_code = static_cast<BYTE>(parsed_command);
    const BYTE register_address = static_cast<BYTE>(parsed_register);

    // Initialize NVAPI (automatically unloaded on exit via NvApiGuard).
    NvApiGuard nvapi;
    NvAPI_Status nvapiStatus = nvapi.init();
    if (nvapiStatus != NVAPI_OK) {
        fprintf(stderr, "NvAPI_Initialize() failed with status %d\n", nvapiStatus);
        return kExitError;
    }

    // Enumerate display handles with explicit bounds check.
    NvDisplayHandle hDisplay_a[kMaxDisplays] = { 0 };
    unsigned int displayCount = 0;
    if (!EnumerateDisplays(hDisplay_a, kMaxDisplays, &displayCount)) {
        return kExitError;
    }

    if (displayCount == 0) {
        fprintf(stderr, "No NVIDIA displays found.\n");
        return kExitNotFound;
    }

    if (mode == Mode::Serial) {
        switch (FindDisplayBySerial(hDisplay_a, displayCount, args[1].c_str(), &display_index)) {
            case SerialLookup::Found:
                break;
            case SerialLookup::Ambiguous:
                fprintf(stderr, "Error: more than one display has EDID serial '%s'.\n", args[1].c_str());
                return kExitError;
            case SerialLookup::NoEdidReadable:
                fprintf(stderr, "Error: could not read the EDID of any display (run --list).\n");
                return kExitNoEdid;
            default:
                fprintf(stderr, "Error: no display with EDID serial '%s' (run --list to view serials).\n", args[1].c_str());
                return kExitNotFound;
        }    } else if (display_index >= displayCount) {
        fprintf(
            stderr,
            "Error: display_index %u out of range (valid range: 0..%u; run --list to view displays).\n",
            display_index,
            displayCount - 1);
        return kExitNotFound;
    }

    NvPhysicalGpuHandle hGpu = { 0 };
    NvU32 outputID = 0;
    if (!GetDisplayTarget(hDisplay_a[display_index], &hGpu, &outputID)) {
        return kExitError;
    }

    BOOL result = WriteValueToMonitor(hGpu, outputID, input_value, command_code, register_address);
    if (!result) {
        fprintf(stderr, "Failed to write value to display.\n");
        return kExitError;
    }

    return kExitOk;
}

// Calculates the XOR checksum of the I2C packet and writes it to the last byte of pbData.
BOOL CalculateI2cChecksum(const NV_I2C_INFO& i2cInfo) {
    if (i2cInfo.pbData == NULL || i2cInfo.cbSize == 0) {
        return FALSE;
    }
    if (i2cInfo.regAddrSize > 0 && i2cInfo.pbI2cRegAddress == NULL) {
        return FALSE;
    }

    // Packet consists of: device address, register address bytes, and data bytes (excluding final checksum byte).
    BYTE checksum = i2cInfo.i2cDevAddress;

    for (NvU32 i = 0; i < i2cInfo.regAddrSize; ++i) {
        checksum ^= i2cInfo.pbI2cRegAddress[i];
    }

    for (NvU32 i = 0; i < i2cInfo.cbSize - 1; ++i) {
        checksum ^= i2cInfo.pbData[i];
    }

    i2cInfo.pbData[i2cInfo.cbSize - 1] = checksum;
    return TRUE;
}

// Writes input_value to the display over the DDC/CI I2C bus.
BOOL WriteValueToMonitor(
    NvPhysicalGpuHandle hPhysicalGpu,
    NvU32 displayId,
    uint16_t input_value,
    BYTE command_code,
    BYTE register_address) {
    // 7-bit I2C address for DDC/CI display control is 0x37.
    // Upper 7 bits hold the slave address, LSB holds Read (1) / Write (0).
    // Hardcoding 0x37 ensures writes only target the DDC/CI channel and never the EDID EEPROM (0x50).
    constexpr NvU8 i2cDeviceAddr = 0x37;
    constexpr NvU8 i2cWriteDeviceAddr = static_cast<NvU8>(i2cDeviceAddr << 1);  // 0x6E

    const BYTE valueHigh = static_cast<BYTE>((input_value >> 8) & 0xFF);
    const BYTE valueLow = static_cast<BYTE>(input_value & 0xFF);

    // DDC/CI "Set VCP Feature" packet:
    //   0x6E - i2cWriteDeviceAddr (slave 0x37, write)
    //   0x?? - register_address (source/host address byte, default 0x51)
    //   0x84 - 0x80 | 4 (4-byte payload length)
    //   0x03 - Set VCP Feature opcode
    //   0x?? - command_code (VCP code)
    //   0x?? - input_value high byte (SH)
    //   0x?? - input_value low byte (SL)
    //   0x?? - XOR checksum over all preceding bytes
    BYTE registerAddr[] = { register_address };
    BYTE modifyBytes[] = { 0x84, 0x03, command_code, valueHigh, valueLow, 0x00 };

    NV_I2C_INFO i2cInfo = { 0 };
    i2cInfo.version = NV_I2C_INFO_VER;
    i2cInfo.displayMask = displayId;
    i2cInfo.bIsDDCPort = TRUE;
    i2cInfo.i2cDevAddress = i2cWriteDeviceAddr;
    i2cInfo.pbI2cRegAddress = registerAddr;
    i2cInfo.regAddrSize = static_cast<NvU32>(sizeof(registerAddr));
    i2cInfo.pbData = modifyBytes;
    i2cInfo.cbSize = static_cast<NvU32>(sizeof(modifyBytes));
    i2cInfo.i2cSpeed = NVAPI_I2C_SPEED_DEPRECATED;
    i2cInfo.i2cSpeedKhz = NVAPI_I2C_SPEED_DEFAULT;

    if (!CalculateI2cChecksum(i2cInfo)) {
        fprintf(stderr, "CalculateI2cChecksum() failed: invalid I2C buffer.\n");
        return FALSE;
    }

    NvAPI_Status nvapiStatus = NvAPI_I2CWrite(hPhysicalGpu, &i2cInfo);
    if (nvapiStatus != NVAPI_OK) {
        fprintf(stderr, "NvAPI_I2CWrite() failed with status %d\n", nvapiStatus);
        return FALSE;
    }

    return TRUE;
}
