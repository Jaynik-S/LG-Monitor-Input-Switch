#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>

#include "nvapi.h"

#pragma comment(lib, "nvapi64.lib")

namespace {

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

}  // namespace

BOOL CalculateI2cChecksum(const NV_I2C_INFO& i2cInfo);
BOOL WriteValueToMonitor(NvPhysicalGpuHandle hPhysicalGpu, NvU32 displayId, BYTE input_value, BYTE command_code, BYTE register_address);

int main(int argc, char* argv[]) {
    int display_index = 0;
    BYTE input_value = 0;
    BYTE command_code = 0;  // VCP code or equivalent
    BYTE register_address = 0x51;

    // Usage: writeValueToDisplay.exe [display_index] [input_value] [command_code]
    // Uses default register address 0x51 used for VCP codes
    if (argc == 4) {
        display_index = atoi(argv[1]);
        input_value = static_cast<BYTE>(strtol(argv[2], NULL, 16));
        command_code = static_cast<BYTE>(strtol(argv[3], NULL, 16));
    }
    // Usage: writeValueToDisplay.exe [display_index] [input_value] [command_code] [register_address]
    else if (argc == 5) {
        display_index = atoi(argv[1]);
        input_value = static_cast<BYTE>(strtol(argv[2], NULL, 16));
        command_code = static_cast<BYTE>(strtol(argv[3], NULL, 16));
        register_address = static_cast<BYTE>(strtol(argv[4], NULL, 16));
    } else {
        fprintf(stderr, "Incorrect number of arguments!\n\n");

        fprintf(stderr, "Arguments:\n");
        fprintf(stderr, "display_index    - Index assigned to monitor (0 for first screen)\n");
        fprintf(stderr, "input_value      - Value to write to screen\n");
        fprintf(stderr, "command_code     - VCP code or other\n");
        fprintf(stderr, "register_address - Address to write to, default 0x51 for VCP codes\n\n");

        fprintf(stderr, "Usage:\n");
        fprintf(stderr, "writeValueToDisplay.exe [display_index] [input_value] [command_code]\n");
        fprintf(stderr, "OR\n");
        fprintf(stderr, "writeValueToDisplay.exe [display_index] [input_value] [command_code] [register_address]\n");
        return 1;
    }

    // Initialize NVAPI (automatically unloaded on exit via NvApiGuard).
    NvApiGuard nvapi;
    NvAPI_Status nvapiStatus = nvapi.init();
    if (nvapiStatus != NVAPI_OK) {
        fprintf(stderr, "NvAPI_Initialize() failed with status %d\n", nvapiStatus);
        return 1;
    }

    // Enumerate display handles with explicit bounds check.
    constexpr unsigned int MAX_DISPLAYS = NVAPI_MAX_PHYSICAL_GPUS * NVAPI_MAX_DISPLAY_HEADS;
    NvDisplayHandle hDisplay_a[MAX_DISPLAYS] = { 0 };
    unsigned int displayCount = 0;

    for (unsigned int i = 0; i < MAX_DISPLAYS; ++i) {
        nvapiStatus = NvAPI_EnumNvidiaDisplayHandle(i, &hDisplay_a[i]);
        if (nvapiStatus == NVAPI_END_ENUMERATION) {
            break;
        }
        if (nvapiStatus != NVAPI_OK) {
            fprintf(stderr, "NvAPI_EnumNvidiaDisplayHandle() failed with status %d\n", nvapiStatus);
            return 1;
        }
        ++displayCount;
    }

    if (displayCount == 0) {
        fprintf(stderr, "No NVIDIA displays found.\n");
        return 1;
    }

    if (display_index < 0 || static_cast<unsigned int>(display_index) >= displayCount) {
        fprintf(stderr, "Invalid display_index %d (valid range: 0..%u).\n", display_index, displayCount - 1);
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
BOOL WriteValueToMonitor(NvPhysicalGpuHandle hPhysicalGpu, NvU32 displayId, BYTE input_value, BYTE command_code, BYTE register_address) {
    // 7-bit I2C address for DDC/CI display control is 0x37.
    // Upper 7 bits hold the slave address, LSB holds Read (1) / Write (0).
    // Hardcoding 0x37 ensures writes only target the DDC/CI channel and never the EDID EEPROM (0x50).
    constexpr NvU8 i2cDeviceAddr = 0x37;
    constexpr NvU8 i2cWriteDeviceAddr = static_cast<NvU8>(i2cDeviceAddr << 1);  // 0x6E

    // DDC/CI "Set VCP Feature" packet:
    //   0x6E - i2cWriteDeviceAddr (slave 0x37, write)
    //   0x?? - register_address (source/host address byte, default 0x51)
    //   0x84 - 0x80 | 4 (4-byte payload length)
    //   0x03 - Set VCP Feature opcode
    //   0x?? - command_code (VCP code)
    //   0x00 - input_value high byte
    //   0x?? - input_value low byte
    //   0x?? - XOR checksum over all preceding bytes
    BYTE registerAddr[] = { register_address };
    BYTE modifyBytes[] = { 0x84, 0x03, command_code, 0x00, input_value, 0x00 };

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
