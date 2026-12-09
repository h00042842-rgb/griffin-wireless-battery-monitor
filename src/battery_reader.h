#pragma once

#include <array>
#include <cstddef>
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

// Median of 3-5 valid samples. Invalid counts are rejected.
inline bool CalculateMedianBatteryPercent(
    const std::array<std::uint8_t, 5>& samples,
    std::size_t count,
    std::uint8_t& median) noexcept {
    if (count < 3 || count > samples.size()) {
        return false;
    }

    auto sorted = samples;
    for (std::size_t i = 1; i < count; ++i) {
        const std::uint8_t value = sorted[i];
        std::size_t j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            --j;
        }
        sorted[j] = value;
    }

    if ((count % 2) == 1) {
        median = sorted[count / 2];
    } else {
        median = static_cast<std::uint8_t>(
            (static_cast<unsigned>(sorted[count / 2 - 1]) +
             static_cast<unsigned>(sorted[count / 2])) / 2);
    }
    return true;
}

// Confirms a changed level with a second nearby measurement to suppress
// one-off receiver fluctuations while still tracking genuine battery changes.
class BatteryPercentStabilizer {
public:
    std::uint8_t Update(std::uint8_t measured, bool reset = false) noexcept {
        if (reset || !initialized_) {
            initialized_ = true;
            stable_ = measured;
            hasPending_ = false;
            return stable_;
        }

        if (measured == stable_) {
            hasPending_ = false;
            return stable_;
        }

        const bool rising = measured > stable_;
        if (!hasPending_ || pendingRising_ != rising ||
            AbsoluteDifference(measured, pending_) > 1) {
            pending_ = measured;
            pendingRising_ = rising;
            hasPending_ = true;
            return stable_;
        }

        stable_ = static_cast<std::uint8_t>(
            (static_cast<unsigned>(pending_) +
             static_cast<unsigned>(measured)) / 2);
        hasPending_ = false;
        return stable_;
    }

    void Reset() noexcept {
        initialized_ = false;
        hasPending_ = false;
        stable_ = 0;
        pending_ = 0;
        pendingRising_ = false;
    }

private:
    static unsigned AbsoluteDifference(std::uint8_t a,
                                       std::uint8_t b) noexcept {
        return a > b ? static_cast<unsigned>(a - b)
                     : static_cast<unsigned>(b - a);
    }

    bool initialized_ = false;
    bool hasPending_ = false;
    bool pendingRising_ = false;
    std::uint8_t stable_ = 0;
    std::uint8_t pending_ = 0;
};

bool IsRedragonControlSoftwareRunning(std::wstring& processName);
ReadResult ReadM602KsBattery();
