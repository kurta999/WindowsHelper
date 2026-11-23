#include "TestFramework.hpp"
#include "CorsairLightingEffects.hpp"

#include <array>

using namespace corsair_lighting;

TEST_CASE(K95LayoutUsesUniqueLedAddressesWithinTheFrame)
{
    std::array<bool, LedCount> seen{};
    for(const Key& key : K95Keys())
    {
        ASSERT_TRUE(key.led < seen.size());
        EXPECT_FALSE(seen[key.led]);
        seen[key.led] = true;
        EXPECT_TRUE(key.x >= 0 && key.x + key.width <= KeyboardWidth);
        EXPECT_TRUE(key.y >= 0 && key.y + key.height <= KeyboardHeight);
    }
    EXPECT_TRUE(seen[0x8f]); // G18
    EXPECT_TRUE(seen[0x50]); // Num Lock
}

TEST_CASE(CorsairRainbowUsesPhysicalDirectionAndSaturation)
{
    const auto left = K95Keys()[0];
    const auto right = K95Keys()[2];
    const double leftPhase = (left.x + left.width / 2) / KeyboardWidth;
    const double rightPhase = (right.x + right.width / 2) / KeyboardWidth;
    const double topPhase = (left.y + left.height / 2) / KeyboardHeight;
    constexpr Rgb red{ 255, 0, 0 };
    constexpr Rgb white{ 255, 255, 255 };
    Options options;
    EXPECT_TRUE(Render(options, leftPhase)[left.led] == red);
    EXPECT_TRUE(Render(options, rightPhase)[right.led] == red);
    EXPECT_FALSE(Render(options, leftPhase)[right.led] == red);
    EXPECT_TRUE(Render(options, 1 + leftPhase)[left.led] == red);
    EXPECT_TRUE(Render(options, 1 + rightPhase)[right.led] == red);

    options.direction = Direction::Left;
    EXPECT_TRUE(Render(options, 1 - rightPhase)[right.led] == red);
    EXPECT_TRUE(Render(options, 1 - leftPhase)[left.led] == red);
    options.direction = Direction::Down;
    EXPECT_TRUE(Render(options, topPhase)[right.led] == red);
    options.direction = Direction::Up;
    EXPECT_TRUE(Render(options, 1 - topPhase)[right.led] == red);
    options.saturation = 0;
    EXPECT_TRUE(Render(options, 0.57)[right.led] == white);
}

TEST_CASE(CorsairEffectsHonorColorBrightnessAndSparkleDensity)
{
    Options options;
    options.first = { 20, 40, 60 };
    options.second = { 60, 120, 180 };
    options.brightness = 50;
    constexpr Rgb first{ 10, 20, 30 };
    constexpr Rgb second{ 30, 60, 90 };

    options.effect = Effect::Solid;
    EXPECT_TRUE(Render(options, 0.0)[0] == first);
    EXPECT_TRUE(Render(options, 0.5)[0] == first);
    options.effect = Effect::Breathing;
    EXPECT_TRUE(Render(options, 0.0)[0] == second);
    EXPECT_TRUE(Render(options, 0.5)[0] == first);
    options.effect = Effect::Sparkle;
    options.density = 0;
    EXPECT_TRUE(Render(options, 0.5)[0] == first);
    options.density = 100;
    EXPECT_TRUE(Render(options, 0.5)[0] == second);
}

TEST_CASE(K95RainbowProducesDifferentUsbFramesAsItMoves)
{
    Options options;
    const auto first = EncodeK95Frame(Render(options, 0.0));
    const auto next = EncodeK95Frame(Render(options, 0.125));
    EXPECT_FALSE(first == next);
    EXPECT_TRUE(first == EncodeK95Frame(Render(options, 1.0)));
}

TEST_CASE(K95StaticRainbowKeepsItsColorsAndSupportsPerKeyOverrides)
{
    Options options;
    options.effect = Effect::StaticRainbow;
    const auto base = Render(options, 0.0);
    EXPECT_TRUE(base == Render(options, 10.5));
    EXPECT_FALSE(base[0x0a] == base[0x16]);
    options.keyColors[0x0a] = Rgb{ 10, 20, 30 };
    const auto custom = Render(options, 10.5);
    EXPECT_TRUE((custom[0x0a] == Rgb{ 10, 20, 30 }));
    EXPECT_TRUE(custom[0x16] == base[0x16]);
    options.effect = Effect::Rainbow;
    EXPECT_TRUE(Render(options, 0.0) == base);
}

TEST_CASE(K95KeyColorsRoundTripAndDifferentiateBlackFromNoOverride)
{
    const auto colors = ParseKeyColors(" 0a:000000  8F:fF3366 invalid 90:eeeeee 02:#3456a");
    EXPECT_TRUE((colors[0x0a] == Rgb{}));
    EXPECT_TRUE((colors[0x8f] == Rgb{ 255, 51, 102 }));
    EXPECT_FALSE(colors[0x02].has_value());
    EXPECT_EQ(FormatKeyColors(colors), std::string("0A:000000 8F:FF3366"));
    EXPECT_TRUE(ParseKeyColors(FormatKeyColors(colors)) == colors);
}

TEST_CASE(K95PreviewExposesAllEighteenMacroKeysInEveryLayout)
{
    for(const auto layout : { Layout::Ansi, Layout::Iso, Layout::Jis })
    {
        std::array<bool, 18> seen{};
        for(const auto& source : K95Keys())
        {
            const auto key = PreviewKey(source, layout);
            if(!key || !IsMacroKey(key->led))
                continue;
            const auto label = KeyLabel(key->led);
            const auto number = std::stoi(std::string(label.substr(1)));
            ASSERT_TRUE(number > 0 && number <= static_cast<int>(seen.size()));
            EXPECT_FALSE(seen[number - 1]);
            seen[number - 1] = true;
        }
        for(const bool present : seen)
            EXPECT_TRUE(present);
    }
}

TEST_CASE(K95FramePacksRgbNibblesAndCommitsTheCompletePayload)
{
    Frame frame{};
    frame[0] = { 255, 32, 224 };
    frame[1] = { 64, 128, 96 };
    frame.back() = { 0, 0, 255 };
    const auto reports = EncodeK95Frame(frame);

    for(std::size_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(reports[i][0], 0);
        EXPECT_EQ(reports[i][1], 0x7f);
        EXPECT_EQ(reports[i][2], i + 1);
        EXPECT_EQ(reports[i][3], i == 3 ? 36 : 60);
        EXPECT_EQ(reports[i][4], 0);
    }
    EXPECT_EQ(reports[0][5], 0x50);  // Red starts at payload byte 0.
    EXPECT_EQ(reports[1][17], 0x36); // Green starts at payload byte 72.
    EXPECT_EQ(reports[2][29], 0x40); // Blue starts at payload byte 144.
    EXPECT_EQ(reports[3][40], 0x07);
    EXPECT_EQ(reports[3][41], 0);
    EXPECT_TRUE((reports.back() == Report{ 0, 0x07, 0x27, 0, 0, 216 }));
}
