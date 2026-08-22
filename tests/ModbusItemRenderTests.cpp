#include "TestFramework.hpp"

#include "ModbusItemRender.hpp"

#include <cstdint>

namespace
{
ModbusItem MakeItem(ModbusBitfieldType type, ModbusValueFormat format)
{
    return ModbusItem(/*name*/ "register", /*fav_level*/ 0, /*offset*/ 0, type, format,
        /*desc*/ std::string{}, /*min_val*/ 0, /*max_val*/ 0, /*value*/ 0);
}
}

TEST_CASE(ModbusRenderFormatsUnsignedDecimal)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetInteger(40000);

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "40000" });
}

// A signed register has to be narrowed to its own width before it is widened
// again; the panel did this with three explicit casts and no test.
TEST_CASE(ModbusRenderFormatsSignedTypesAsNegative)
{
    auto sixteen = MakeItem(MBT_I16, ModbusValueFormat::MVF_DEC);
    sixteen.m_Value.SetInteger(0xFFFFu);
    EXPECT_EQ(RenderModbusItem(sixteen).text, std::string{ "-1" });

    auto thirty_two = MakeItem(MBT_I32, ModbusValueFormat::MVF_DEC);
    thirty_two.m_Value.SetInteger(0xFFFFFFFFu);
    EXPECT_EQ(RenderModbusItem(thirty_two).text, std::string{ "-1" });

    auto sixty_four = MakeItem(MBT_I64, ModbusValueFormat::MVF_DEC);
    sixty_four.m_Value.SetInteger(0xFFFFFFFFFFFFFFFFull);
    EXPECT_EQ(RenderModbusItem(sixty_four).text, std::string{ "-1" });
}

TEST_CASE(ModbusRenderFormatsUnsignedTypesWithTheTopBitSetAsPositive)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetInteger(0xFFFFu);

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "65535" });
}

TEST_CASE(ModbusRenderFormatsHex)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_HEX);
    item.m_Value.SetInteger(0xBEEFu);

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "BEEF" });
}

// Leading zeros are trimmed, and a zero value still shows one digit rather than
// an empty cell.
TEST_CASE(ModbusRenderFormatsBinaryWithoutLeadingZeros)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_BIN);
    item.m_Value.SetInteger(0b1011u);
    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "1011" });

    auto zero = MakeItem(MBT_UI16, ModbusValueFormat::MVF_BIN);
    zero.m_Value.SetInteger(0);
    EXPECT_EQ(RenderModbusItem(zero).text, std::string{ "0" });
}

TEST_CASE(ModbusRenderHonoursFloatPrecision)
{
    auto item = MakeItem(MBT_FLOAT, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetFloat(1.23456F);
    item.m_FloatPrecision = 2;

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "1.23" });
}

TEST_CASE(ModbusRenderAppliesLinearScaling)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetInteger(500);
    item.m_ValueScaling.enabled = true;
    item.m_ValueScaling.x1 = 0;
    item.m_ValueScaling.x2 = 1000;
    item.m_ValueScaling.y1 = 0;
    item.m_ValueScaling.y2 = 100;
    item.m_ValueScaling.precision = 1;

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "50.0" });
}

// Scaling with x1 == x2 would divide by zero, so it is not "active" and the raw
// value is shown instead.
TEST_CASE(ModbusRenderIgnoresDegenerateScaling)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetInteger(500);
    item.m_ValueScaling.enabled = true;
    item.m_ValueScaling.x1 = 10;
    item.m_ValueScaling.x2 = 10;
    item.m_ValueScaling.y1 = 0;
    item.m_ValueScaling.y2 = 100;

    EXPECT_EQ(RenderModbusItem(item).text, std::string{ "500" });
}

TEST_CASE(ModbusRenderUsesTheItemsOwnColoursWhenNoRuleMatches)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_color = 0x00112233u;
    item.m_bg_color = 0x00445566u;

    const auto render = RenderModbusItem(item);
    EXPECT_TRUE(render.color == std::optional<uint32_t>{ 0x00112233u });
    EXPECT_TRUE(render.background_color == std::optional<uint32_t>{ 0x00445566u });
}

// A rule that sets only one of the two colours must leave the other alone.
TEST_CASE(ModbusRenderLetsAConditionalRuleOverrideEachColourIndependently)
{
    auto item = MakeItem(MBT_UI16, ModbusValueFormat::MVF_DEC);
    item.m_Value.SetInteger(5);
    item.m_color = 0x00112233u;
    item.m_bg_color = 0x00445566u;

    item.m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::EqualTo;
    item.m_ConditionalColors[0].value = 5.0;
    item.m_ConditionalColors[0].background_color = 0x00AABBCCu;

    const auto render = RenderModbusItem(item);
    EXPECT_TRUE(render.color == std::optional<uint32_t>{ 0x00112233u });
    EXPECT_TRUE(render.background_color == std::optional<uint32_t>{ 0x00AABBCCu });
}
