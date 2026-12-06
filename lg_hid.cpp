#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <setupapi.h>
#if defined(__has_include)
#if __has_include(<hidsdi.h>)
#include <hidsdi.h>
#include <hidpi.h>
#else
#include <ddk/hidsdi.h>
#include <ddk/hidpi.h>
#endif
#else
#include <hidsdi.h>
#include <hidpi.h>
#endif

#include <stdio.h>
#include <wchar.h>

#include <string>
#include <vector>

#include "lg_hid.h"
#include "lg_hid_protocol.h"

#ifdef _MSC_VER
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")
#endif

namespace lg {

namespace {

struct HandleCloser {
    HANDLE handle;
    explicit HandleCloser(HANDLE h) : handle(h) {}
    ~HandleCloser() {
        if (handle != INVALID_HANDLE_VALUE && handle != NULL) {
            CloseHandle(handle);
        }
    }
    HandleCloser(const HandleCloser&) = delete;
    HandleCloser& operator=(const HandleCloser&) = delete;
};

struct Candidate {
    std::wstring path;
    USHORT inputLength = 0;
    USHORT outputLength = 0;
};

std::wstring Lower(std::wstring s) {
    for (auto& c : s) {
        c = static_cast<wchar_t>(towlower(c));
    }
    return s;
}

// Finds HID interfaces with VID 043E / PID 9A8A, interface MI_00, usage page 0xFF00.
std::vector<Candidate> FindCandidates() {
    std::vector<Candidate> found;

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO info = SetupDiGetClassDevsW(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE) {
        return found;
    }

    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA ifData = {};
        ifData.cbSize = sizeof(ifData);
        if (!SetupDiEnumDeviceInterfaces(info, NULL, &hidGuid, index, &ifData)) {
            break;
        }

        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(info, &ifData, NULL, 0, &needed, NULL);
        if (needed == 0) {
            continue;
        }
        std::vector<BYTE> buffer(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(info, &ifData, detail, needed, NULL, NULL)) {
            continue;
        }

        // Cheap path filter first so we never open unrelated devices (keyboards, mice...).
        const std::wstring path = detail->DevicePath;
        const std::wstring lower = Lower(path);
        if (lower.find(L"vid_043e&pid_9a8a") == std::wstring::npos || lower.find(L"mi_00") == std::wstring::npos) {
            continue;
        }

        // Query access only (no read/write rights) to inspect attributes and usage page.
        HANDLE probe = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (probe == INVALID_HANDLE_VALUE) {
            continue;
        }
        HandleCloser closer(probe);

        HIDD_ATTRIBUTES attributes = {};
        attributes.Size = sizeof(attributes);
        if (!HidD_GetAttributes(probe, &attributes) || attributes.VendorID != kVid || attributes.ProductID != kPid) {
            continue;
        }

        PHIDP_PREPARSED_DATA preparsed = NULL;
        if (!HidD_GetPreparsedData(probe, &preparsed)) {
            continue;
        }
        HIDP_CAPS caps = {};
        const bool capsOk = (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS);
        HidD_FreePreparsedData(preparsed);
        if (!capsOk || caps.UsagePage != kUsagePage) {
            continue;
        }

        Candidate candidate;
        candidate.path = path;
        candidate.inputLength = caps.InputReportByteLength;
        candidate.outputLength = caps.OutputReportByteLength;
        found.push_back(candidate);
    }

    SetupDiDestroyDeviceInfoList(info);
    return found;
}

class Bridge {
public:
    Bridge(HANDLE handle, USHORT inputLength) : handle_(handle), inputLength_(inputLength) {
        event_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    ~Bridge() {
        if (event_ != NULL) CloseHandle(event_);
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    bool Valid() const { return event_ != NULL; }

    // Windows HID requires the leading report ID byte (0 = unnumbered reports).
    bool Send(const std::vector<uint8_t>& payload, bool verbose) {
        if (payload.size() > kReportSize) {
            return false;
        }
        if (verbose) Dump("TX", payload.data(), payload.size());

        std::vector<uint8_t> report(kBufferSize, 0);
        for (size_t i = 0; i < payload.size(); ++i) {
            report[i + 1] = payload[i];
        }

        OVERLAPPED overlapped = {};
        overlapped.hEvent = event_;
        ResetEvent(event_);
        DWORD written = 0;
        if (!WriteFile(handle_, report.data(), static_cast<DWORD>(report.size()), &written, &overlapped)) {
            if (GetLastError() != ERROR_IO_PENDING) {
                return false;
            }
            if (WaitForSingleObject(event_, 1000) != WAIT_OBJECT_0) {
                CancelIoEx(handle_, &overlapped);
                GetOverlappedResult(handle_, &overlapped, &written, TRUE);
                return false;
            }
            if (!GetOverlappedResult(handle_, &overlapped, &written, FALSE)) {
                return false;
            }
        }
        return written == kBufferSize;
    }

    // Returns the number of payload bytes received (0 on timeout). Like hidapi, a leading zero
    // report ID is stripped so byte 0 of the result is the bridge's length byte.
    size_t Receive(uint8_t* out, size_t capacity, DWORD timeoutMs, bool verbose) {
        std::vector<uint8_t> buffer(inputLength_ > kBufferSize ? inputLength_ : kBufferSize, 0);

        OVERLAPPED overlapped = {};
        overlapped.hEvent = event_;
        ResetEvent(event_);
        DWORD read = 0;
        if (!ReadFile(handle_, buffer.data(), inputLength_, &read, &overlapped)) {
            if (GetLastError() != ERROR_IO_PENDING) {
                return 0;
            }
            if (WaitForSingleObject(event_, timeoutMs) != WAIT_OBJECT_0) {
                CancelIoEx(handle_, &overlapped);
                GetOverlappedResult(handle_, &overlapped, &read, TRUE);
                if (verbose) printf("RX: timeout\n");
                return 0;
            }
            if (!GetOverlappedResult(handle_, &overlapped, &read, FALSE)) {
                return 0;
            }
        }

        const uint8_t* data = buffer.data();
        size_t length = read;
        if (length > 0 && data[0] == 0x00) {
            ++data;
            --length;
        }
        if (length > capacity) {
            length = capacity;
        }
        for (size_t i = 0; i < length; ++i) {
            out[i] = data[i];
        }
        if (verbose) Dump("RX", out, length);
        return length;
    }

private:
    static void Dump(const char* label, const uint8_t* data, size_t length) {
        printf("%s:", label);
        for (size_t i = 0; i < length; ++i) {
            printf(" %02X", data[i]);
        }
        printf("\n");
    }

    HANDLE handle_;
    HANDLE event_ = NULL;
    USHORT inputLength_;
};

}  // namespace

const char* ToString(HidResult result) {
    switch (result) {
        case HidResult::Ok: return "ok";
        case HidResult::DeviceNotFound: return "UltraGear HID interface not found";
        case HidResult::OpenFailed: return "could not open UltraGear HID interface";
        case HidResult::HandshakeFailed: return "USB handshake failed";
        case HidResult::WriteFailed: return "HID write failed";
        case HidResult::BridgeError: return "USB bridge reported a nonzero status";
        case HidResult::NoAck: return "request sent but no acknowledgement received";
    }
    return "unknown";
}

int ListBridgeDevices() {
    const std::vector<Candidate> devices = FindCandidates();
    for (const Candidate& d : devices) {
        wprintf(L"%ls (input=%u, output=%u)\n", d.path.c_str(), d.inputLength, d.outputLength);
    }
    return static_cast<int>(devices.size());
}

HidResult SetVcp(uint8_t code, uint16_t value, uint8_t source, bool verbose) {
    const std::vector<Candidate> devices = FindCandidates();
    if (devices.size() != 1) {
        // The reference script also refuses to continue unless exactly one interface matches.
        return HidResult::DeviceNotFound;
    }
    const Candidate& device = devices[0];
    if (device.outputLength != kBufferSize || device.inputLength < kBufferSize) {
        fprintf(stderr, "Unexpected HID report sizes (input=%u, output=%u, expected 65)\n",
                device.inputLength, device.outputLength);
        return HidResult::OpenFailed;
    }

    HANDLE handle = CreateFileW(device.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                FILE_FLAG_OVERLAPPED, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        return HidResult::OpenFailed;
    }
    Bridge bridge(handle, device.inputLength);
    if (!bridge.Valid()) {
        return HidResult::OpenFailed;
    }

    uint8_t sequence = 0;
    uint8_t response[kBufferSize] = {};

    // --- USB initialization: exact handshake captured from LG OnScreen Control ---
    if (!bridge.Send(BuildHandshake(), verbose)) {
        return HidResult::WriteFailed;
    }
    const size_t handshakeLength = bridge.Receive(response, sizeof(response), kHandshakeTimeoutMs, verbose);
    if (!IsHandshakeReply(response, handshakeLength)) {
        return HidResult::HandshakeFailed;
    }
    Sleep(kInterCommandDelayMs);

    // --- Set VCP: native I2C write, wait, native I2C read request, then wait for its reply ---
    const std::vector<uint8_t> payload = BuildSetVcpPayload(code, value, source);
    if (!bridge.Send(BuildWriteRequest(NextSequence(&sequence), payload), verbose)) {
        return HidResult::WriteFailed;
    }
    Sleep(kInterCommandDelayMs);

    const uint8_t readSequence = NextSequence(&sequence);
    if (!bridge.Send(BuildReadRequest(readSequence, source, payload), verbose)) {
        return HidResult::WriteFailed;
    }

    for (int attempt = 0; attempt < kWriteAckAttempts; ++attempt) {
        const size_t length = bridge.Receive(response, sizeof(response), kWriteAckTimeoutMs, verbose);
        if (length == 0) {
            continue;
        }
        if (!IsReplyFor(response, length, readSequence)) {
            continue;  // e.g. the acknowledgement of the preceding write request
        }
        return response[3] == 0 ? HidResult::Ok : HidResult::BridgeError;
    }
    return HidResult::NoAck;
}

}  // namespace lg
