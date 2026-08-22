#include <gtest/gtest.h>

#include "ModbusConditionalColors.hpp"

namespace
{
std::unique_ptr<ModbusItem> Item(ModbusBitfieldType type, uint64_t value)
{
    return std::make_unique<ModbusItem>("item", 0, 0, type, ModbusValueFormat::MVF_DEC, "", 0, 0, value);
}
}

TEST(ModbusConditionalColors, FindsFirstMatchingRule)
{
    auto item = Item(ModbusBitfieldType::MBT_UI16, 100);
    item->m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::GreaterThanOrEqualTo;
    item->m_ConditionalColors[0].value = 100;
    item->m_ConditionalColors[0].color = 0x00FF00;
    item->m_ConditionalColors[1].comparison = ModbusConditionalColorComparison::GreaterThan;
    item->m_ConditionalColors[1].value = 50;
    item->m_ConditionalColors[1].color = 0xFF0000;

    const ModbusConditionalColorRule* rule = FindMatchingModbusConditionalColorRule(*item);

    ASSERT_NE(rule, nullptr);
    EXPECT_EQ(rule->color, 0x00FF00);
}

TEST(ModbusConditionalColors, UsesSignedRegisterValueForComparisons)
{
    auto item = Item(ModbusBitfieldType::MBT_I16, 0xFFFF);
    item->m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::LessThan;
    item->m_ConditionalColors[0].value = 0;
    item->m_ConditionalColors[0].background_color = 0x000000;

    const ModbusConditionalColorRule* rule = FindMatchingModbusConditionalColorRule(*item);

    ASSERT_NE(rule, nullptr);
    EXPECT_EQ(rule->background_color, 0x000000);
}

TEST(ModbusConditionalColors, UsesFloatValueForComparisons)
{
    auto item = Item(ModbusBitfieldType::MBT_FLOAT, 0);
    item->m_Value.SetFloat(12.5f);
    item->m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::GreaterThan;
    item->m_ConditionalColors[0].value = 12.0;

    EXPECT_NE(FindMatchingModbusConditionalColorRule(*item), nullptr);
}

TEST(ModbusConditionalColors, NotUsedRuleDoesNotMatch)
{
    auto item = Item(ModbusBitfieldType::MBT_UI16, 100);
    item->m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::NotUsed;
    item->m_ConditionalColors[0].value = 100;

    EXPECT_EQ(FindMatchingModbusConditionalColorRule(*item), nullptr);
}


