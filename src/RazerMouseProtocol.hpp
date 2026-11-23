#pragma once

#include "utils/Rgb.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string_view>

namespace razer_mouse
{
inline constexpr unsigned short Vendor = 0x1532;
inline constexpr unsigned short DeathAdderElite = 0x005c;

enum class Effect { Static, Spectrum, Breathing, Reactive, Off };
enum class Zone : unsigned char { Wheel = 0x01, Logo = 0x04 };
inline constexpr std::array Zones{ Zone::Logo, Zone::Wheel };

// Rotate hue while keeping the chosen color's saturation and value.
[[nodiscard]] constexpr utils::Rgb RotateHue(utils::Rgb color, unsigned degrees)
{
    const auto [low, high] = std::minmax({ color.r, color.g, color.b });
    const int chroma = high - low;
    if(chroma == 0)
        return color;

    // Each of the six hue sectors spans one chroma, so zero rotation is exact.
    int hue = color.g - color.b;
    if(high == color.g)
        hue = 2 * chroma + color.b - color.r;
    else if(high == color.b)
        hue = 4 * chroma + color.r - color.g;

    const int fullTurn = 6 * chroma;
    hue = (hue + fullTurn + static_cast<int>(degrees % 360) * chroma / 60) % fullTurn;
    const int step = hue % chroma;
    const auto rising = static_cast<unsigned char>(low + step);
    const auto falling = static_cast<unsigned char>(high - step);
    switch(hue / chroma)
    {
        case 0: return { high, rising, low };
        case 1: return { falling, high, low };
        case 2: return { low, high, rising };
        case 3: return { low, falling, high };
        case 4: return { rising, low, high };
        default: return { high, low, falling };
    }
}

// Values match the button-down flags in RAWMOUSE.usButtonFlags.
struct Button
{
    const char* label;
    const char* key;
    unsigned short downFlag;
};

inline constexpr std::array Buttons{
    Button{ "Back side button", "RazerMouseBack", 0x0040 },
    Button{ "Forward side button", "RazerMouseForward", 0x0100 },
    Button{ "Scroll-wheel click", "RazerMouseMiddle", 0x0010 },
};

[[nodiscard]] inline bool IsDeathAdderMousePath(std::wstring_view path)
{
    constexpr std::wstring_view prefix = LR"(\\?\HID#VID_1532&PID_005C&MI_00#)";
    return path.size() >= prefix.size() && std::ranges::equal(prefix, path.substr(0, prefix.size()),
        [](wchar_t expected, wchar_t actual)
        {
            if(actual >= L'a' && actual <= L'z')
                actual -= L'a' - L'A';
            return expected == actual;
        });
}

using Report = std::array<unsigned char, 91>; // Windows report ID followed by 90 Razer bytes.

[[nodiscard]] constexpr unsigned char Checksum(const Report& report)
{
    unsigned char sum = 0;
    for(std::size_t i = 3; i < 89; ++i)
        sum ^= report[i];
    return sum;
}

[[nodiscard]] constexpr Report MakeReport(unsigned char commandClass, unsigned char command,
    std::initializer_list<unsigned char> arguments)
{
    Report report{};
    report[2] = 0x3f;
    report[6] = static_cast<unsigned char>(arguments.size());
    report[7] = commandClass;
    report[8] = command;
    std::ranges::copy(arguments, report.begin() + 9);
    report[89] = Checksum(report);
    return report;
}

[[nodiscard]] constexpr bool IsResponse(const Report& command, const Report& response)
{
    return response[0] == 0 && response[2] == command[2] && response[7] == command[7] &&
        response[8] == command[8] && response[89] == Checksum(response);
}

[[nodiscard]] constexpr Report BrightnessReport(Zone zone, int percent)
{
    const auto level = static_cast<unsigned char>((std::clamp(percent, 0, 100) * 255 + 50) / 100);
    return MakeReport(0x0f, 0x04, { 0, static_cast<unsigned char>(zone), level });
}

[[nodiscard]] constexpr Report EffectReport(Zone zone, Effect effect, utils::Rgb color, int reactiveDuration)
{
    // Extended matrix effect command, sent with the volatile storage selector.
    // https://github.com/openrazer/openrazer/blob/master/driver/razerchromacommon.c
    const auto led = static_cast<unsigned char>(zone);
    switch(effect)
    {
        case Effect::Static: return MakeReport(0x0f, 0x02, { 0, led, 1, 0, 0, 1, color.r, color.g, color.b });
        case Effect::Spectrum: return MakeReport(0x0f, 0x02, { 0, led, 3, 0, 0, 0 });
        case Effect::Breathing: return MakeReport(0x0f, 0x02, { 0, led, 2, 1, 0, 1, color.r, color.g, color.b });
        case Effect::Reactive: return MakeReport(0x0f, 0x02, { 0, led, 5, 0,
            static_cast<unsigned char>(std::clamp(reactiveDuration, 1, 3)), 1, color.r, color.g, color.b });
        case Effect::Off: return MakeReport(0x0f, 0x02, { 0, led, 0, 0, 0, 0 });
    }
    return MakeReport(0x0f, 0x02, { 0, led, 0, 0, 0, 0 });
}
}
