#include "TestFramework.hpp"
#include "RazerMouse.hpp"

#include <span>

using namespace razer_mouse;

TEST_CASE(DeathAdderEliteUsesTheMouseCollectionForMacros)
{
    EXPECT_TRUE(IsDeathAdderMousePath(LR"(\\?\hid#vid_1532&pid_005c&mi_00#path)"));
    EXPECT_FALSE(IsDeathAdderMousePath(LR"(\\?\hid#vid_1532&pid_005c&mi_01#path)"));
    EXPECT_FALSE(IsDeathAdderMousePath(LR"(\\?\hid#vid_1b1c&pid_005c&mi_00#path)"));
    EXPECT_FALSE(IsDeathAdderMousePath(LR"(\\?\hid#vid_1532&pid_005c2&mi_00#path)"));
    EXPECT_FALSE(IsDeathAdderMousePath(L""));
}

TEST_CASE(DeathAdderEliteEncodesPerZoneColorsAndBrightness)
{
    const auto logo = EffectReport(Zone::Logo, Effect::Static, { 0x12, 0x34, 0x56 }, 2);
    const auto wheel = EffectReport(Zone::Wheel, Effect::Breathing, { 0xab, 0xcd, 0xef }, 2);
    EXPECT_EQ(logo[0], 0);
    EXPECT_EQ(logo[2], 0x3f);
    EXPECT_EQ(logo[6], 9);
    EXPECT_EQ(logo[7], 0x0f);
    EXPECT_EQ(logo[8], 0x02);
    EXPECT_TRUE(std::ranges::equal(std::span(logo).subspan(9, 9),
        std::array<unsigned char, 9>{ 0, 4, 1, 0, 0, 1, 0x12, 0x34, 0x56 }));
    EXPECT_EQ(logo[89], 0x70);
    EXPECT_EQ(wheel[10], 1);
    EXPECT_EQ(wheel[11], 2);
    EXPECT_EQ(wheel[12], 1);
    EXPECT_EQ(wheel[15], 0xab);
    const auto bright = BrightnessReport(Zone::Wheel, 70);
    EXPECT_EQ(bright[8], 4);
    EXPECT_EQ(bright[10], 1);
    EXPECT_EQ(bright[11], 179);
    EXPECT_EQ(BrightnessReport(Zone::Logo, 115)[11], 255);
}

TEST_CASE(DeathAdderEliteCyclesSelectedZonesFromTheirOwnColors)
{
    Lighting lighting;
    lighting.effect = Effect::Spectrum;
    lighting.colors = { utils::Rgb{ 220, 35, 20 }, utils::Rgb{ 0, 0, 255 } };

    EXPECT_TRUE(lighting.ColorAt(0) == lighting.colors[0]);
    EXPECT_TRUE(lighting.ColorAt(1) == lighting.colors[1]);
    EXPECT_TRUE((lighting.ColorAt(0, 120) == utils::Rgb{ 20, 220, 35 }));
    EXPECT_TRUE((lighting.ColorAt(1, 120) == utils::Rgb{ 255, 0, 0 }));
    EXPECT_TRUE(lighting.ColorAt(0, 360) == lighting.colors[0]);

    lighting.cycle[0] = false;
    EXPECT_TRUE(lighting.ColorAt(0, 120) == lighting.colors[0]);
    EXPECT_TRUE(lighting.ColorAt(1, 120) != lighting.colors[1]);
    lighting.effect = Effect::Breathing;
    EXPECT_TRUE(lighting.ColorAt(1, 120) == lighting.colors[1]);
}

TEST_CASE(DeathAdderEliteRejectsAnUnrelatedOrCorruptHidResponse)
{
    const auto request = EffectReport(Zone::Logo, Effect::Off, {}, 2);
    auto response = request;
    response[1] = 2;
    EXPECT_TRUE(IsResponse(request, response));
    ++response[89];
    EXPECT_FALSE(IsResponse(request, response));
    response = request;
    response[8] = 0x04;
    response[89] = Checksum(response);
    EXPECT_FALSE(IsResponse(request, response));
}
