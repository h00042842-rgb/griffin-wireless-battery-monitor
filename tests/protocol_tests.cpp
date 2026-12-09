#include "battery_reader.h"

#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>

int main() {
    BatteryReading reading{};

    const std::array<std::uint8_t, 8> onBattery{
        0x05, 0x90, 0x11, 73, 0, 0, 0, 0
    };
    assert(ParseBatteryReport(onBattery, reading));
    assert(reading.percent == 73);
    assert(!reading.usbConnected);
    assert(!reading.charging);

    const std::array<std::uint8_t, 8> charging{
        0x05, 0x90, 0x10, 42, 0, 0, 0, 0
    };
    assert(ParseBatteryReport(charging, reading));
    assert(reading.percent == 42);
    assert(reading.usbConnected);
    assert(reading.charging);

    const std::array<std::uint8_t, 8> fullyCharged{
        0x05, 0x90, 0x10, 100, 0, 0, 0, 0
    };
    assert(ParseBatteryReport(fullyCharged, reading));
    assert(reading.percent == 100);
    assert(reading.usbConnected);
    assert(!reading.charging);

    const std::array<std::uint8_t, 8> wrongCommand{
        0x05, 0x80, 0x11, 73, 0, 0, 0, 0
    };
    assert(!ParseBatteryReport(wrongCommand, reading));

    const std::array<std::uint8_t, 8> zeroLevel{
        0x05, 0x90, 0x11, 0, 0, 0, 0, 0
    };
    assert(!ParseBatteryReport(zeroLevel, reading));

    const std::array<std::uint8_t, 8> outOfRange{
        0x05, 0x90, 0x11, 101, 0, 0, 0, 0
    };
    assert(!ParseBatteryReport(outOfRange, reading));

    const std::array<std::uint8_t, 8> unknownState{
        0x05, 0x90, 0x12, 73, 0, 0, 0, 0
    };
    assert(!ParseBatteryReport(unknownState, reading));

    // Median-of-five rejects isolated jumps from the receiver.
    std::uint8_t median = 0;
    const std::array<std::uint8_t, 5> noisySamples{71, 74, 72, 73, 72};
    assert(CalculateMedianBatteryPercent(noisySamples, noisySamples.size(), median));
    assert(median == 72);

    const std::array<std::uint8_t, 5> oneOutlier{99, 73, 74, 72, 73};
    assert(CalculateMedianBatteryPercent(oneOutlier, oneOutlier.size(), median));
    assert(median == 73);

    assert(!CalculateMedianBatteryPercent(noisySamples, 2, median));

    // The displayed value changes only after a second nearby measurement.
    BatteryPercentStabilizer stabilizer;
    assert(stabilizer.Update(71) == 71);
    assert(stabilizer.Update(74) == 71);
    assert(stabilizer.Update(72) == 71);
    assert(stabilizer.Update(73) == 72);
    assert(stabilizer.Update(71) == 72);
    assert(stabilizer.Update(71) == 71);
    assert(stabilizer.Update(55, true) == 55);

    return 0;
}
