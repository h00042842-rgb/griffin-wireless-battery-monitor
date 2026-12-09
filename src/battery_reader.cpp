#include "battery_reader.h"

#include <windows.h>
#include <tlhelp32.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <hidclass.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <string>
#include <vector>

namespace {

constexpr USHORT kVendorId = 0x258A;
constexpr USHORT kProductId = 0x002F;
constexpr USAGE kVendorUsagePage = 0xFF00;
constexpr USAGE kVendorUsage = 0x0001;
constexpr ULONG kFeatureReportLength = 8;
constexpr BYTE kReportId = 0x05;
constexpr BYTE kBatteryCommand = 0x90;
constexpr DWORD kQueryDelayMs = 20;
constexpr DWORD kSampleSpacingMs = 80;
constexpr std::size_t kBatterySampleCount = 5;

// GUID_DEVINTERFACE_HID from the Windows HID class interface definition.
constexpr GUID kHidInterfaceGuid{
    0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}
};

class UniqueHandle {
public:
    explicit UniqueHandle(HANDLE value = INVALID_HANDLE_VALUE) noexcept : value_(value) {}
    ~UniqueHandle() {
        if (value_ != INVALID_HANDLE_VALUE && value_ != nullptr) {
            CloseHandle(value_);
        }
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    HANDLE get() const noexcept { return value_; }
    explicit operator bool() const noexcept {
        return value_ != INVALID_HANDLE_VALUE && value_ != nullptr;
    }

private:
    HANDLE value_;
};

class DeviceInfoSet {
public:
    explicit DeviceInfoSet(HDEVINFO value) noexcept : value_(value) {}
    ~DeviceInfoSet() {
        if (value_ != INVALID_HANDLE_VALUE) {
            SetupDiDestroyDeviceInfoList(value_);
        }
    }
    DeviceInfoSet(const DeviceInfoSet&) = delete;
    DeviceInfoSet& operator=(const DeviceInfoSet&) = delete;
    HDEVINFO get() const noexcept { return value_; }

private:
    HDEVINFO value_;
};

bool IsTargetCollection(HANDLE device) {
    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(device, &attributes)) {
        return false;
    }
    if (attributes.VendorID != kVendorId || attributes.ProductID != kProductId) {
        return false;
    }

    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (!HidD_GetPreparsedData(device, &preparsed)) {
        return false;
    }

    HIDP_CAPS caps{};
    const NTSTATUS result = HidP_GetCaps(preparsed, &caps);
    HidD_FreePreparsedData(preparsed);

    return result == HIDP_STATUS_SUCCESS
        && caps.UsagePage == kVendorUsagePage
        && caps.Usage == kVendorUsage
        && caps.FeatureReportByteLength == kFeatureReportLength;
}

bool QueryBattery(HANDLE device, BatteryReading& reading, DWORD& error) {
    // This is the same read-only request used by the M602-KS vendor software.
    // No settings, profiles, buttons, DPI, lighting or firmware commands are sent.
    std::array<BYTE, kFeatureReportLength> request{
        kReportId, kBatteryCommand, 0, 0, 0, 0, 0, 0
    };

    if (!HidD_SetFeature(device, request.data(),
                         static_cast<ULONG>(request.size()))) {
        error = GetLastError();
        return false;
    }

    Sleep(kQueryDelayMs);

    std::array<BYTE, kFeatureReportLength> response{};
    response[0] = kReportId;

    if (!HidD_GetFeature(device, response.data(),
                         static_cast<ULONG>(response.size()))) {
        error = GetLastError();
        return false;
    }

    std::array<std::uint8_t, kFeatureReportLength> parsed{};
    std::copy(response.begin(), response.end(), parsed.begin());

    if (!ParseBatteryReport(parsed, reading)) {
        error = ERROR_INVALID_DATA;
        return false;
    }

    error = ERROR_SUCCESS;
    return true;
}

std::wstring GetDevicePath(HDEVINFO set,
                           SP_DEVICE_INTERFACE_DATA& interfaceData,
                           SP_DEVINFO_DATA& deviceInfo) {
    DWORD requiredSize = 0;
    SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0,
                                     &requiredSize, nullptr);
    if (requiredSize == 0) {
        return {};
    }

    std::vector<BYTE> buffer(requiredSize);
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

    if (!SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail,
                                          requiredSize, nullptr, &deviceInfo)) {
        return {};
    }

    return detail->DevicePath;
}

} // namespace

bool IsRedragonControlSoftwareRunning(std::wstring& processName) {
    // These are the executable names used by the Redragon mouse package.
    // When one is running, polling is suspended to avoid sharing the receiver's
    // vendor HID feature-report channel with the configuration utility.
    constexpr const wchar_t* kBlockedProcesses[] = {
        L"RDCfg.exe",
        L"OemDrv.exe",
        L"M602-KS Gaming Mouse.exe",
        L"M 602-KS Gaming Mouse.exe",
        L"Redragon_M602KS_Software.exe"
    };

    UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) {
        return false;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(), &entry)) {
        return false;
    }

    do {
        for (const auto* blocked : kBlockedProcesses) {
            if (_wcsicmp(entry.szExeFile, blocked) == 0) {
                processName = entry.szExeFile;
                return true;
            }
        }
    } while (Process32NextW(snapshot.get(), &entry));

    return false;
}

ReadResult ReadM602KsBattery() {
    ReadResult result{};

    std::wstring nativeProcess;
    if (IsRedragonControlSoftwareRunning(nativeProcess)) {
        result.status = ReadStatus::NativeSoftwareRunning;
        result.detail = L"Обнаружено родное ПО Redragon: " + nativeProcess;
        return result;
    }

    DeviceInfoSet devices(SetupDiGetClassDevsW(
        &kHidInterfaceGuid, nullptr, nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE));

    if (devices.get() == INVALID_HANDLE_VALUE) {
        result.status = ReadStatus::Error;
        result.win32Error = GetLastError();
        result.detail = L"Не удалось перечислить HID-устройства.";
        return result;
    }

    bool matchingCollectionFound = false;
    DWORD lastError = ERROR_SUCCESS;

    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);

        if (!SetupDiEnumDeviceInterfaces(devices.get(), nullptr,
                                         &kHidInterfaceGuid, index,
                                         &interfaceData)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) {
                break;
            }
            continue;
        }

        SP_DEVINFO_DATA deviceInfo{};
        deviceInfo.cbSize = sizeof(deviceInfo);
        const std::wstring path = GetDevicePath(
            devices.get(), interfaceData, deviceInfo);
        if (path.empty()) {
            continue;
        }

        UniqueHandle device(CreateFileW(
            path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr));

        if (!device) {
            const DWORD openError = GetLastError();
            if (openError == ERROR_ACCESS_DENIED ||
                openError == ERROR_SHARING_VIOLATION) {
                lastError = openError;
            }
            continue;
        }

        if (!IsTargetCollection(device.get())) {
            continue;
        }

        matchingCollectionFound = true;

        // A single report can vary by several percentage points. Take five
        // independent read-only samples and use their median, not the last
        // response. The receiver is queried only with its native 8-byte
        // battery request; no settings or configuration commands are sent.
        std::array<std::uint8_t, kBatterySampleCount> batterySamples{};
        std::array<bool, kBatterySampleCount> usbStates{};
        std::size_t validSamples = 0;

        for (std::size_t sampleIndex = 0;
             sampleIndex < kBatterySampleCount; ++sampleIndex) {
            BatteryReading sample{};
            DWORD queryError = ERROR_SUCCESS;

            if (QueryBattery(device.get(), sample, queryError)) {
                batterySamples[validSamples] = sample.percent;
                usbStates[validSamples] = sample.usbConnected;
                ++validSamples;
            } else {
                lastError = queryError;
            }

            if (sampleIndex + 1 < kBatterySampleCount) {
                Sleep(kSampleSpacingMs);
            }
        }

        if (validSamples < 3) {
            continue;
        }

        // If the cable state changes while sampling, use the state reported
        // by the majority of valid samples and discard samples from the
        // minority state.
        std::size_t usbCount = 0;
        for (std::size_t i = 0; i < validSamples; ++i) {
            if (usbStates[i]) {
                ++usbCount;
            }
        }
        const bool majorityUsbConnected = usbCount * 2 >= validSamples;

        std::array<std::uint8_t, kBatterySampleCount> matchingSamples{};
        std::size_t matchingCount = 0;
        for (std::size_t i = 0; i < validSamples; ++i) {
            if (usbStates[i] == majorityUsbConnected) {
                matchingSamples[matchingCount++] = batterySamples[i];
            }
        }

        std::uint8_t medianPercent = 0;
        if (matchingCount < 3 ||
            !CalculateMedianBatteryPercent(
                matchingSamples, matchingCount, medianPercent)) {
            lastError = ERROR_INVALID_DATA;
            continue;
        }

        result.status = ReadStatus::Ok;
        result.reading.percent = medianPercent;
        result.reading.usbConnected = majorityUsbConnected;
        result.reading.charging =
            majorityUsbConnected && medianPercent < 100;
        result.detail = result.reading.usbConnected
            ? (result.reading.charging
                ? L"Мышь подключена кабелем и заряжается."
                : L"Мышь подключена кабелем.")
            : L"Работа от аккумулятора.";
        result.win32Error = ERROR_SUCCESS;
        return result;
    }

    if (!matchingCollectionFound && lastError == ERROR_SUCCESS) {
        result.status = ReadStatus::NotFound;
        result.detail = L"USB-приёмник Redragon M602-KS не найден.";
        return result;
    }

    if (lastError == ERROR_ACCESS_DENIED ||
        lastError == ERROR_SHARING_VIOLATION) {
        result.status = ReadStatus::AccessDenied;
        result.win32Error = lastError;
        result.detail = L"Нет доступа к HID-интерфейсу приёмника. Возможно, его использует другая программа.";
        return result;
    }

    result.status = ReadStatus::NoResponse;
    result.win32Error = lastError;
    result.detail = L"Недостаточно корректных ответов приёмника для надёжного определения заряда.";
    return result;
}
