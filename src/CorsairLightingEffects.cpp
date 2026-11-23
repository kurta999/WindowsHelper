#include "CorsairLightingEffects.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace corsair_lighting
{
namespace
{
// Physical K95 RGB positions indexed by the LED addresses documented by ckb-next.
// https://github.com/ckb-next/ckb-next/blob/master/src/daemon/keymap.c
constexpr Key Keys[]{
    // Macro bank, three columns by six rows.
    {0x0a, 0, 1.15}, {0x16, 1, 1.15}, {0x22, 2, 1.15},
    {0x2e, 0, 2.15}, {0x3a, 1, 2.15}, {0x46, 2, 2.15},
    {0x52, 0, 3.15}, {0x5e, 1, 3.15}, {0x6a, 2, 3.15},
    {0x76, 0, 4.15}, {0x3b, 1, 4.15}, {0x47, 2, 4.15},
    {0x53, 0, 5.15}, {0x5f, 1, 5.15}, {0x6b, 2, 5.15},
    {0x77, 0, 6.15}, {0x83, 1, 6.15}, {0x8f, 2, 6.15},
    // Profile and media controls.
    {0x0b, 3.5, 0}, {0x17, 4.5, 0}, {0x23, 5.5, 0}, {0x2f, 6.5, 0},
    {0x89, 18.75, 0}, {0x08, 19.75, 0}, {0x14, 23, 0},
    {0x20, 22, 1.15}, {0x2c, 23, 1.15}, {0x38, 24, 1.15}, {0x44, 25, 1.15},
    // Function row and navigation keys.
    {0x00, 3.5, 1.15}, {0x0c, 5.25, 1.15}, {0x18, 6.25, 1.15}, {0x24, 7.25, 1.15},
    {0x30, 8.25, 1.15}, {0x3c, 10, 1.15}, {0x48, 11, 1.15}, {0x54, 12, 1.15},
    {0x60, 13, 1.15}, {0x6c, 14.5, 1.15}, {0x78, 15.5, 1.15}, {0x84, 16.5, 1.15},
    {0x06, 17.5, 1.15}, {0x12, 18.75, 1.15}, {0x1e, 19.75, 1.15}, {0x2a, 20.75, 1.15},
    // Main keyboard in physical row order.
    {0x01, 3.5, 2.3}, {0x0d, 4.5, 2.3}, {0x19, 5.5, 2.3}, {0x25, 6.5, 2.3},
    {0x31, 7.5, 2.3}, {0x3d, 8.5, 2.3}, {0x49, 9.5, 2.3}, {0x55, 10.5, 2.3},
    {0x61, 11.5, 2.3}, {0x6d, 12.5, 2.3}, {0x79, 13.5, 2.3}, {0x85, 14.5, 2.3},
    {0x07, 15.5, 2.3}, {0x1f, 16.5, 2.3, 2},
    {0x02, 3.5, 3.3, 1.5}, {0x0e, 5, 3.3}, {0x1a, 6, 3.3}, {0x26, 7, 3.3},
    {0x32, 8, 3.3}, {0x3e, 9, 3.3}, {0x4a, 10, 3.3}, {0x56, 11, 3.3},
    {0x62, 12, 3.3}, {0x6e, 13, 3.3}, {0x7a, 14, 3.3}, {0x86, 15, 3.3},
    {0x5a, 16, 3.3}, {0x66, 17, 3.3, 1.5},
    {0x03, 3.5, 4.3, 1.75}, {0x0f, 5.25, 4.3}, {0x1b, 6.25, 4.3}, {0x27, 7.25, 4.3},
    {0x33, 8.25, 4.3}, {0x3f, 9.25, 4.3}, {0x4b, 10.25, 4.3}, {0x57, 11.25, 4.3},
    {0x63, 12.25, 4.3}, {0x6f, 13.25, 4.3}, {0x7b, 14.25, 4.3}, {0x87, 15.25, 4.3},
    {0x7e, 16.25, 4.3, 2.25},
    {0x04, 3.5, 5.3, 2.25}, {0x1c, 5.75, 5.3}, {0x28, 6.75, 5.3}, {0x34, 7.75, 5.3},
    {0x40, 8.75, 5.3}, {0x4c, 9.75, 5.3}, {0x58, 10.75, 5.3}, {0x64, 11.75, 5.3},
    {0x70, 12.75, 5.3}, {0x7c, 13.75, 5.3}, {0x88, 14.75, 5.3}, {0x4f, 15.75, 5.3, 2.75},
    {0x05, 3.5, 6.3, 1.5}, {0x11, 5, 6.3, 1.25}, {0x1d, 6.25, 6.3, 1.25},
    {0x35, 7.5, 6.3, 6.5}, {0x59, 14, 6.3, 1.25}, {0x65, 15.25, 6.3, 1.25},
    {0x71, 16.5, 6.3, 1}, {0x5b, 17.5, 6.3, 1},
    // Navigation cluster and numeric keypad.
    {0x36, 18.75, 2.3}, {0x42, 19.75, 2.3}, {0x4e, 20.75, 2.3},
    {0x2b, 18.75, 3.3}, {0x37, 19.75, 3.3}, {0x43, 20.75, 3.3},
    {0x67, 19.75, 5.3}, {0x73, 18.75, 6.3}, {0x7f, 19.75, 6.3}, {0x8b, 20.75, 6.3},
    {0x50, 22, 2.3}, {0x5c, 23, 2.3}, {0x68, 24, 2.3}, {0x74, 25, 2.3},
    {0x09, 22, 3.3}, {0x15, 23, 3.3}, {0x21, 24, 3.3}, {0x80, 25, 3.3, 1, 2},
    {0x39, 22, 4.3}, {0x45, 23, 4.3}, {0x51, 24, 4.3},
    {0x5d, 22, 5.3}, {0x69, 23, 5.3}, {0x75, 24, 5.3}, {0x8c, 25, 5.3, 1, 2},
    {0x81, 22, 6.3, 2}, {0x8d, 24, 6.3},
    // Alternate ISO/JIS positions share the same effects.
    {0x72, 16.25, 4.3, 1, 1, true}, {0x10, 4.75, 5.3, 1, 1, true},
    {0x13, 16.5, 2.3, 1, 1, true}, {0x8a, 15.75, 5.3, 1, 1, true},
    {0x29, 7.5, 6.3, 1, 1, true}, {0x41, 12.5, 6.3, 1, 1, true},
    {0x4d, 13.5, 6.3, 1, 1, true},
};

constexpr std::array<std::string_view, LedCount> Labels{
    "Esc", "\x60", "Tab", "Caps", "Shift", "Ctrl", "F12", "=", "Lock", "Num 7", "G1", "MR",
    "F1", "1", "Q", "A", "ISO", "Win", "PrtSc", "Yen", "Mute", "Num 8", "G2", "M1",
    "F2", "2", "W", "S", "Z", "Alt", "ScrLk", "Back", "Stop", "Num 9", "G3", "M2",
    "F3", "3", "E", "D", "X", "Muhenkan", "Pause", "Del", "Prev", "", "G4", "M3",
    "F4", "4", "R", "F", "C", "Space", "Ins", "End", "Play", "Num 4", "G5", "G11",
    "F5", "5", "T", "G", "V", "Henkan", "Home", "PgDn", "Next", "Num 5", "G6", "G12",
    "F6", "6", "Y", "H", "B", "Kana", "PgUp", "Shift", "Num", "Num 6", "G7", "G13",
    "F7", "7", "U", "J", "N", "Alt", "]", "Ctrl", "Num /", "Num 1", "G8", "G14",
    "F8", "8", "I", "K", "M", "Win", "\\", "Up", "Num *", "Num 2", "G9", "G15",
    "F9", "9", "O", "L", ",", "Menu", "#", "Left", "Num -", "Num 3", "G10", "G16",
    "F10", "0", "P", ";", ".", "", "Enter", "Down", "Num +", "Num 0", "", "G17",
    "F11", "-", "[", "'", "/", "Light", "Ro", "Right", "Num Enter", "Num .", "", "G18",
};

double Fraction(double value) { return value - std::floor(value); }

Rgb Blend(Rgb first, Rgb second, double amount)
{
    const auto channel = [amount](std::uint8_t a, std::uint8_t b)
    {
        return static_cast<std::uint8_t>(std::lround(std::lerp(a, b, amount)));
    };
    return { channel(first.r, second.r), channel(first.g, second.g), channel(first.b, second.b) };
}

double Wave(double phase)
{
    return (1.0 + std::cos(2.0 * std::numbers::pi * Fraction(phase))) * 0.5;
}

Rgb Rainbow(double phase, double saturation)
{
    const auto channel = [phase, saturation](double offset)
    {
        const double ramp = std::abs(Fraction(phase + offset) * 6.0 - 3.0);
        return static_cast<std::uint8_t>(std::lround(255.0 * std::lerp(1.0,
            std::clamp(ramp - 1.0, 0.0, 1.0), saturation)));
    };
    return { channel(0.0), channel(2.0 / 3.0), channel(1.0 / 3.0) };
}

double Position(const Key& key, Direction direction)
{
    const double x = (key.x + key.width * 0.5) / KeyboardWidth;
    const double y = (key.y + key.height * 0.5) / KeyboardHeight;
    switch(direction)
    {
        case Direction::Right: return x;
        case Direction::Left: return 1.0 - x;
        case Direction::Down: return y;
        case Direction::Up: return 1.0 - y;
    }
    return x;
}

double Sparkle(const Key& key, double phase, double density)
{
    const double shifted = phase + Fraction(key.led * 0.6180339887);
    auto seed = static_cast<std::uint32_t>(std::fmod(std::floor(shifted), 65536.0));
    seed = (seed * 144u + key.led) * 0x9E3779B9u;
    seed ^= seed >> 16;
    seed *= 0x85EBCA6Bu;
    const double chance = static_cast<double>(seed & 0xFFFFu) / 65536.0;
    return chance < density ? 1.0 - Wave(shifted) : 0.0;
}
}

std::span<const Key> K95Keys() { return Keys; }

std::optional<Key> PreviewKey(Key key, Layout layout)
{
    if(key.alternate)
    {
        if(key.led == 0x10 || key.led == 0x72)
            return layout == Layout::Iso ? std::optional{key} : std::nullopt;
        return layout == Layout::Jis ? std::optional{key} : std::nullopt;
    }
    if(layout == Layout::Iso)
    {
        if(key.led == 0x66) return std::nullopt;
        if(key.led == 0x04) key.width = 1.25;
        if(key.led == 0x7e)
        {
            key.x = 17.25;
            key.y = 3.3;
            key.width = 1.25;
            key.height = 2;
        }
    }
    if(layout == Layout::Jis)
    {
        if(key.led == 0x1f) { key.x += 1; key.width = 1; }
        if(key.led == 0x4f) { key.x += 1; key.width -= 1; }
        if(key.led == 0x35) { key.x += 1; key.width = 4; }
        if(key.led == 0x59) { key.x += 0.5; key.width -= 0.5; }
    }
    return key;
}

std::string_view KeyLabel(std::uint8_t led) { return led < Labels.size() ? Labels[led] : std::string_view{}; }

bool IsMacroKey(std::uint8_t led)
{
    const auto label = KeyLabel(led);
    return label.size() >= 2 && label.front() == 'G' && label[1] >= '0' && label[1] <= '9';
}

KeyColors ParseKeyColors(std::string_view value)
{
    KeyColors colors{};
    while(!value.empty())
    {
        const auto end = value.find_first_of(" \t");
        const auto token = value.substr(0, end);
        if(token.size() == 9 && token[2] == ':')
        {
            unsigned int led = 0, color = 0;
            const char* const begin = token.data();
            const auto id = std::from_chars(begin, begin + 2, led, 16);
            const auto rgb = std::from_chars(begin + 3, begin + 9, color, 16);
            if(id.ec == std::errc{} && id.ptr == begin + 2 && led < colors.size() &&
                rgb.ec == std::errc{} && rgb.ptr == begin + 9)
            {
                colors[led] = Rgb{ static_cast<std::uint8_t>(color >> 16),
                    static_cast<std::uint8_t>(color >> 8), static_cast<std::uint8_t>(color) };
            }
        }
        if(end == std::string_view::npos)
            break;
        value.remove_prefix(end + 1);
    }
    return colors;
}

std::string FormatKeyColors(const KeyColors& colors)
{
    constexpr std::string_view hex = "0123456789ABCDEF";
    std::string value;
    const auto appendByte = [&](unsigned int byte)
    {
        value += hex[byte >> 4];
        value += hex[byte & 15];
    };
    for(std::size_t led = 0; led < colors.size(); ++led)
    {
        if(!colors[led])
            continue;
        if(!value.empty())
            value += ' ';
        appendByte(static_cast<unsigned int>(led));
        value += ':';
        appendByte(colors[led]->r);
        appendByte(colors[led]->g);
        appendByte(colors[led]->b);
    }
    return value;
}

Frame Render(const Options& options, double phase)
{
    Frame frame{};
    const double brightness = options.brightness / 100.0;
    const double width = options.width / 100.0;
    for(const Key& key : Keys)
    {
        Rgb color = options.first;
        switch(options.effect)
        {
            case Effect::StaticRainbow:
            case Effect::Rainbow:
                // Wrap the hue while phase keeps advancing in the selected direction.
                color = Rainbow((IsStatic(options.effect) ? 0.0 : phase) -
                    Position(PreviewKey(key, options.layout).value_or(key), options.direction) / width,
                    options.saturation / 100.0);
                break;
            case Effect::ColorWave:
                color = Blend(options.first, options.second, Wave(phase -
                    Position(PreviewKey(key, options.layout).value_or(key), options.direction) / width));
                break;
            case Effect::Breathing:
                color = Blend(options.first, options.second, Wave(phase));
                break;
            case Effect::Sparkle:
                color = Blend(options.first, options.second, Sparkle(key, phase, options.density / 100.0));
                break;
            case Effect::Solid:
                break;
        }
        if(IsStatic(options.effect) && options.keyColors[key.led])
            color = *options.keyColors[key.led];
        frame[key.led] = Blend({}, color, brightness);
    }
    return frame;
}

Reports EncodeK95Frame(const Frame& frame)
{
    // First-generation K95 RGB uses three packed channels. Each byte carries two
    // inverted 3-bit levels, followed by an explicit commit for the 216-byte payload.
    constexpr std::array channels{ &Rgb::r, &Rgb::g, &Rgb::b };
    constexpr std::size_t payload = 60;
    constexpr std::size_t packedSize = LedCount * channels.size() / 2;
    Reports reports{};
    for(std::size_t packet = 0; packet < 4; ++packet)
    {
        reports[packet] = { 0, 0x7f, static_cast<unsigned char>(packet + 1),
            static_cast<unsigned char>(std::min(payload, packedSize - packet * payload)) };
    }

    std::size_t offset = 0;
    for(const auto channel : channels)
    {
        for(std::size_t i = 0; i < frame.size(); i += 2, ++offset)
        {
            const auto low = 7u - (frame[i].*channel >> 5);
            const auto high = 7u - (frame[i + 1].*channel >> 5);
            reports[offset / payload][5 + offset % payload] = static_cast<unsigned char>((high << 4) | low);
        }
    }
    reports.back() = { 0, 0x07, 0x27, 0, 0, static_cast<unsigned char>(packedSize) };
    return reports;
}
}
