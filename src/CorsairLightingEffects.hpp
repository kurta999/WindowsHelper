#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace corsair_lighting
{
enum class Effect { Rainbow, ColorWave, Breathing, Sparkle, Solid, StaticRainbow };
enum class Direction { Right, Left, Down, Up };
enum class Layout { Ansi, Iso, Jis };

struct Rgb
{
    std::uint8_t r, g, b;
    bool operator==(const Rgb&) const = default;
};

inline constexpr std::size_t LedCount = 144;
using KeyColors = std::array<std::optional<Rgb>, LedCount>;

struct Options
{
    bool enabled = false;
    bool startOnLaunch = false;
    Effect effect = Effect::Rainbow;
    Direction direction = Direction::Right;
    Layout layout = Layout::Ansi;
    int speed = 50;
    int brightness = 100;
    int width = 100;
    int density = 25;
    int saturation = 100;
    Rgb first{ 0, 128, 255 };
    Rgb second{ 192, 0, 255 };
    KeyColors keyColors;
    bool operator==(const Options&) const = default;
};

struct Key
{
    std::uint8_t led;
    double x, y;
    double width = 1.0, height = 1.0;
    bool alternate = false;  // LED position for a different physical key layout.
};

inline constexpr double KeyboardWidth = 26.0;
inline constexpr double KeyboardHeight = 7.3;
using Frame = std::array<Rgb, LedCount>;
using Report = std::array<unsigned char, 65>;  // Unnumbered HID report, with leading zero for Windows.
using Reports = std::array<Report, 5>;

[[nodiscard]] std::span<const Key> K95Keys();
[[nodiscard]] std::optional<Key> PreviewKey(Key key, Layout layout);
[[nodiscard]] std::string_view KeyLabel(std::uint8_t led);
[[nodiscard]] bool IsMacroKey(std::uint8_t led);
[[nodiscard]] constexpr bool IsStatic(Effect effect)
{
    return effect == Effect::Solid || effect == Effect::StaticRainbow;
}
[[nodiscard]] KeyColors ParseKeyColors(std::string_view value);
[[nodiscard]] std::string FormatKeyColors(const KeyColors& colors);
[[nodiscard]] Frame Render(const Options& options, double phase);
[[nodiscard]] Reports EncodeK95Frame(const Frame& frame);
[[nodiscard]] constexpr Report K95LightingMode(bool software)
{
    return software ? Report{ 0, 0x07, 0x05, 0x02, 0, 0x03 } : Report{ 0, 0x07, 0x04, 0x01 };
}
}
