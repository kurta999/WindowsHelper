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
