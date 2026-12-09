#pragma once

#include <array>
#include <cstdint>
#include <string>

enum class ReadStatus {
    Ok,
    NotFound,
    NativeSoftwareRunning,
    AccessDenied,
    NoResponse,
    Error
};

struct BatteryReading {
    std::uint8_t percent = 0;
    bool usbConnected = false;
    bool charging = false;
};

struct ReadResult {
    ReadStatus status = ReadStatus::Error;
    BatteryReading reading{};
    std::wstring detail;
    unsigned long win32Error = 0;
};

// M602-KS report 5 response:
// 05 90 11 <percent> ... = wireless battery
// 05 90 10 <percent> ... = USB cable connected
// A zero or out-of-range level is treated as invalid, never as 0%.
inline bool ParseBatteryReport(const std::array<std::uint8_t, 8>& report,
                               BatteryReading& reading) noexcept {
    if (report[0] != 0x05 || report[1] != 0x90) {
        return false;
    }

    if (report[2] != 0x10 && report[2] != 0x11) {
        return false;
    }

    if (report[3] < 1 || report[3] > 100) {
        return false;
    }

    reading.percent = report[3];
    reading.usbConnected = report[2] == 0x10;
    reading.charging = reading.usbConnected && reading.percent < 100;
    return true;
}

bool IsRedragonControlSoftwareRunning(std::wstring& processName);
ReadResult ReadM602KsBattery();
