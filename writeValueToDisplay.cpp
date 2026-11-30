#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvapi.h"

#pragma comment(lib, "nvapi64.lib")

namespace {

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
    fprintf(stream, "  writeValueToDisplay.exe <display_index> <input_value> <command_code> [register_address]\n\n");
    fprintf(stream, "Arguments:\n");
    fprintf(stream, "  --list, -l        List active NVIDIA displays with their NVAPI display_index\n");
    fprintf(stream, "  --help, -h        Show this help message\n");
    fprintf(stream, "  display_index     Non-negative decimal NVAPI display index (use --list to check)\n");
    fprintf(stream, "  input_value       Hexadecimal value to write (0x00..0xFFFF)\n");
    fprintf(stream, "  command_code      Hexadecimal VCP or vendor command code (0x00..0xFF)\n");
    fprintf(stream, "  register_address  Hexadecimal DDC/CI source address byte (0x00..0xFF, default 0x51)\n");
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

int ListDisplays() {
    NvApiGuard nvapi;
    NvAPI_Status status = nvapi.init();
    if (status != NVAPI_OK) {
        fprintf(stderr, "NvAPI_Initialize() failed with status %d\n", status);
        return 1;
    }

    NvDisplayHandle handles[kMaxDisplays] = { 0 };
    unsigned int displayCount = 0;
    if (!EnumerateDisplays(handles, kMaxDisplays, &displayCount)) {
        return 1;
    }

    if (displayCount == 0) {
        printf("No NVIDIA displays found.\n");
        return 0;
    }

    for (unsigned int i = 0; i < displayCount; ++i) {
        NvAPI_ShortString displayName = { 0 };
        const char* nameStr = "<unknown>";
        if (NvAPI_GetAssociatedNvidiaDisplayName(handles[i], displayName) == NVAPI_OK && displayName[0] != '\0') {
            nameStr = displayName;
        }

        NvU32 outputId = 0;
        if (NvAPI_GetAssociatedDisplayOutputId(handles[i], &outputId) == NVAPI_OK) {
            printf("%u: %s (outputId=0x%08X)\n", i, nameStr, static_cast<unsigned int>(outputId));
        } else {
            printf("%u: %s (outputId=<unavailable>)\n", i, nameStr);
        }
    }

    return 0;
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
    if (argc == 2) {
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
            PrintUsage(stdout);
            return 0;
        }
        if (strcmp(argv[1], "--list") == 0 || strcmp(argv[1], "-l") == 0) {
            return ListDisplays();
        }
    }

    if (argc != 4 && argc != 5) {
        fprintf(stderr, "Error: incorrect number of arguments.\n\n");
        PrintUsage(stderr);
        return 1;
    }

    unsigned int display_index = 0;
    unsigned long parsed_input = 0;
    unsigned long parsed_command = 0;
    unsigned long parsed_register = 0x51;

    if (!ParseDisplayIndex(argv[1], &display_index)) {
        fprintf(stderr, "Error: invalid display_index '%s' (expected a non-negative decimal integer).\n", argv[1]);
        return 1;
    }
    if (!ParseHexUint(argv[2], 0xFFFF, &parsed_input)) {
        fprintf(stderr, "Error: invalid input_value '%s' (expected hex 0x00..0xFFFF).\n", argv[2]);
        return 1;
    }
    if (!ParseHexUint(argv[3], 0xFF, &parsed_command)) {
        fprintf(stderr, "Error: invalid command_code '%s' (expected hex 0x00..0xFF).\n", argv[3]);
        return 1;
    }
    if (argc == 5 && !ParseHexUint(argv[4], 0xFF, &parsed_register)) {
        fprintf(stderr, "Error: invalid register_address '%s' (expected hex 0x00..0xFF).\n", argv[4]);
        return 1;
    }

    const uint16_t input_value = static_cast<uint16_t>(parsed_input);
    const BYTE command_code = static_cast<BYTE>(parsed_command);
    const BYTE register_address = static_cast<BYTE>(parsed_register);

    // Initialize NVAPI (automatically unloaded on exit via NvApiGuard).
    NvApiGuard nvapi;
    NvAPI_Status nvapiStatus = nvapi.init();
    if (nvapiStatus != NVAPI_OK) {
        fprintf(stderr, "NvAPI_Initialize() failed with status %d\n", nvapiStatus);
        return 1;
    }

    // Enumerate display handles with explicit bounds check.
    NvDisplayHandle hDisplay_a[kMaxDisplays] = { 0 };
    unsigned int displayCount = 0;
    if (!EnumerateDisplays(hDisplay_a, kMaxDisplays, &displayCount)) {
        return 1;
    }

    if (displayCount == 0) {
        fprintf(stderr, "No NVIDIA displays found.\n");
        return 1;
    }

    if (display_index >= displayCount) {
        fprintf(
            stderr,
            "Error: display_index %u out of range (valid range: 0..%u; run --list to view displays).\n",
            display_index,
            displayCount - 1);
        return 1;
    }

    // Get physical GPU handles associated with display handle.
    NvPhysicalGpuHandle hGpus[NVAPI_MAX_PHYSICAL_GPUS] = { 0 };
    NvU32 gpuCount = 0;
    nvapiStatus = NvAPI_GetPhysicalGPUsFromDisplay(hDisplay_a[display_index], hGpus, &gpuCount);
    if (nvapiStatus != NVAPI_OK || gpuCount == 0) {
        fprintf(stderr, "NvAPI_GetPhysicalGPUsFromDisplay() failed with status %d (gpuCount=%u)\n", nvapiStatus, gpuCount);
        return 1;
    }

    // Get the display output ID for subsequent I2C calls via NVAPI.
    NvU32 outputID = 0;
    nvapiStatus = NvAPI_GetAssociatedDisplayOutputId(hDisplay_a[display_index], &outputID);
    if (nvapiStatus != NVAPI_OK) {
        fprintf(stderr, "NvAPI_GetAssociatedDisplayOutputId() failed with status %d\n", nvapiStatus);
        return 1;
    }

    BOOL result = WriteValueToMonitor(hGpus[0], outputID, input_value, command_code, register_address);
    if (!result) {
        fprintf(stderr, "Failed to write value to display.\n");
        return 1;
    }

    return 0;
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
