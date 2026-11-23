#pragma once

#include <cstdint>

namespace utils
{
struct Rgb
{
    std::uint8_t r, g, b;
    bool operator==(const Rgb&) const = default;
};

[[nodiscard]] constexpr std::uint32_t PackRgb(Rgb color)
{
    return (std::uint32_t{color.r} << 16) | (std::uint32_t{color.g} << 8) | color.b;
}

[[nodiscard]] constexpr Rgb UnpackRgb(std::uint32_t value, Rgb fallback = {})
{
    if(value > 0xffffffu)
        return fallback;
    return { static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value) };
}
}
