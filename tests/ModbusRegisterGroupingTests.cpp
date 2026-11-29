#include <gtest/gtest.h>

#include "ModbusRegisterGrouping.hpp"

#include <memory>

namespace
{
constexpr uint32_t kBranchA = 0x01;
constexpr uint32_t kBranchB = 0x02;

std::unique_ptr<ModbusItem> MakeItem(size_t offset, ModbusBitfieldType type, uint32_t branch = kBranchA)
{
    auto item = std::make_unique<ModbusItem>("reg", 0, offset, type, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    item->branches = branch;
    return item;
}

std::vector<std::pair<size_t, size_t>> ToPairs(const std::vector<ModbusRegisterRange>& ranges)
{
    std::vector<std::pair<size_t, size_t>> result;
    for(const auto& range : ranges)
        result.push_back({ range.offset, range.count });
    return result;
}
}

TEST(ModbusRegisterGrouping, EmptyInputProducesNoRanges)
{
    ModbusItemType items;

    EXPECT_TRUE(BuildContiguousModbusRegisterRanges(items, kBranchA).empty());
}

TEST(ModbusRegisterGrouping, MergesMultiWordRegistersWhenNextOffsetStartsAtPreviousEnd)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI32));
    items.push_back(MakeItem(2, ModbusBitfieldType::MBT_FLOAT));
    items.push_back(MakeItem(4, ModbusBitfieldType::MBT_I32));
    items.push_back(MakeItem(6, ModbusBitfieldType::MBT_FLOAT));
    items.push_back(MakeItem(8, ModbusBitfieldType::MBT_DOUBLE));
    items.push_back(MakeItem(12, ModbusBitfieldType::MBT_UI64));
    items.push_back(MakeItem(16, ModbusBitfieldType::MBT_I64));
    items.push_back(MakeItem(20, ModbusBitfieldType::MBT_UI16));

    EXPECT_EQ(ToPairs(BuildContiguousModbusRegisterRanges(items, kBranchA)), (std::vector<std::pair<size_t, size_t>>{ { 0, 21 } }));
}

TEST(ModbusRegisterGrouping, SplitsWhenThereIsAGapBetweenOccupiedRegisters)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(1, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(4, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(8, ModbusBitfieldType::MBT_UI32));
    items.push_back(MakeItem(10, ModbusBitfieldType::MBT_UI16));

    EXPECT_EQ(ToPairs(BuildContiguousModbusRegisterRanges(items, kBranchA)), (std::vector<std::pair<size_t, size_t>>{
        { 0, 2 },
        { 4, 1 },
        { 8, 3 },
    }));
}

TEST(ModbusRegisterGrouping, SortsUnorderedConfigAndMergesOverlappingRanges)
{
    ModbusItemType items;
    items.push_back(MakeItem(10, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI32));
    items.push_back(MakeItem(1, ModbusBitfieldType::MBT_FLOAT));
    items.push_back(MakeItem(3, ModbusBitfieldType::MBT_UI16));

    EXPECT_EQ(ToPairs(BuildContiguousModbusRegisterRanges(items, kBranchA)), (std::vector<std::pair<size_t, size_t>>{
        { 0, 4 },
        { 10, 1 },
    }));
}

TEST(ModbusRegisterGrouping, SkipsRegistersThatDoNotBelongToTheActiveBranch)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI16, kBranchA));
    items.push_back(MakeItem(1, ModbusBitfieldType::MBT_UI16, kBranchB));
    items.push_back(MakeItem(2, ModbusBitfieldType::MBT_UI16, kBranchA));

    EXPECT_EQ(ToPairs(BuildContiguousModbusRegisterRanges(items, kBranchA)), (std::vector<std::pair<size_t, size_t>>{
        { 0, 1 },
        { 2, 1 },
    }));
}

TEST(ModbusRegisterGrouping, InputRegistersUseTheSameReadGroupsAsHoldingRegisters)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI32));
    items.push_back(MakeItem(2, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(6, ModbusBitfieldType::MBT_FLOAT));

    std::vector<std::pair<uint16_t, uint16_t>> holding_calls;
    const auto holding = ReadGroupedModbusRegisters(items, kBranchA,
        [&holding_calls](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint16_t>>
        {
            holding_calls.push_back({ offset, count });
            if(offset == 0)
                return std::vector<uint16_t>{ 10, 11, 12 };
            return std::vector<uint16_t>{ 16, 17 };
        });

    std::vector<std::pair<uint16_t, uint16_t>> input_calls;
    const auto input = ReadGroupedModbusRegisters(items, kBranchA,
        [&input_calls](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint16_t>>
        {
            input_calls.push_back({ offset, count });
            if(offset == 0)
                return std::vector<uint16_t>{ 20, 21, 22 };
            return std::vector<uint16_t>{ 26, 27 };
        });

    ASSERT_TRUE(holding.has_value());
    ASSERT_TRUE(input.has_value());
    EXPECT_EQ(holding_calls, (std::vector<std::pair<uint16_t, uint16_t>>{ { 0, 3 }, { 6, 2 } }));
    EXPECT_EQ(input_calls, holding_calls);
    EXPECT_EQ(holding->read_count, 2);
    EXPECT_EQ(input->read_count, 2);
    EXPECT_EQ(holding->values, (std::map<size_t, uint16_t>{ { 0, 10 }, { 1, 11 }, { 2, 12 }, { 6, 16 }, { 7, 17 } }));
    EXPECT_EQ(input->values, (std::map<size_t, uint16_t>{ { 0, 20 }, { 1, 21 }, { 2, 22 }, { 6, 26 }, { 7, 27 } }));
}

TEST(ModbusRegisterGrouping, SkipsAPartialGroupWithoutDiscardingOtherGroups)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(8, ModbusBitfieldType::MBT_UI32));
    items.push_back(MakeItem(20, ModbusBitfieldType::MBT_UI16));

    size_t read_count = 0;
    const auto input = ReadGroupedModbusRegisters(items, kBranchA,
        [&read_count](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint16_t>>
        {
            read_count++;
            if(offset == 0)
                return std::vector<uint16_t>{ 0x1000 };
            if(offset == 8)
            {
                EXPECT_EQ(count, 2);
                return std::vector<uint16_t>{ 0x1234 };
            }
            return std::vector<uint16_t>{ 0x2000 };
        });

    ASSERT_TRUE(input.has_value());
    EXPECT_EQ(read_count, 3);
    EXPECT_EQ(input->read_count, 3);
    EXPECT_EQ(input->failed_read_count, 1);
    EXPECT_EQ(input->values, (std::map<size_t, uint16_t>{ { 0, 0x1000 }, { 20, 0x2000 } }));
}

TEST(ModbusRegisterGrouping, KeepsSuccessfulHoldingGroupsWhenLastGroupFails)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(1, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(2000, ModbusBitfieldType::MBT_UI16));

    const auto holding = ReadGroupedModbusRegisters(items, kBranchA,
        [](uint16_t offset, uint16_t) -> std::optional<std::vector<uint16_t>>
        {
            if(offset == 40000)
                return std::vector<uint16_t>{ 10, 11 };
            return std::nullopt;
        }, 40000);

    ASSERT_TRUE(holding.has_value());
    EXPECT_EQ(holding->read_count, 2);
    EXPECT_EQ(holding->failed_read_count, 1);
    EXPECT_EQ(holding->values, (std::map<size_t, uint16_t>{ { 0, 10 }, { 1, 11 } }));
}

TEST(ModbusRegisterGrouping, AddsDeviceBaseToRequestsButKeepsResultOffsetsRelative)
{
    ModbusItemType items;
    items.push_back(MakeItem(2, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(3, ModbusBitfieldType::MBT_UI16));

    std::vector<std::pair<uint16_t, uint16_t>> calls;
    const auto result = ReadGroupedModbusRegisters(items, kBranchA,
        [&calls](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint16_t>>
        {
            calls.push_back({ offset, count });
            return std::vector<uint16_t>{ 12, 13 };
        }, 40000);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(calls, (std::vector<std::pair<uint16_t, uint16_t>>{ { 40002, 2 } }));
    EXPECT_EQ(result->values, (std::map<size_t, uint16_t>{ { 2, 12 }, { 3, 13 } }));
}

TEST(ModbusRegisterGrouping, UsesExplicitJsonSpanForBlockRegisterReads)
{
    ModbusItemType items;
    items.push_back(MakeItem(1052, ModbusBitfieldType::MBT_UI16));
    items.push_back(MakeItem(1053, ModbusBitfieldType::MBT_UI16));
    items.back()->m_RegisterSize = 65;

    std::vector<std::pair<uint16_t, uint16_t>> calls;
    const auto result = ReadGroupedModbusRegisters(items, kBranchA,
        [&calls](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint16_t>>
        {
            calls.push_back({ offset, count });
            return std::vector<uint16_t>(count, 0x1234);
        }, 30000);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(calls, (std::vector<std::pair<uint16_t, uint16_t>>{ { 31052, 66 } }));
    EXPECT_EQ(result->values.size(), 66);
    EXPECT_EQ(result->values.at(1117), 0x1234);
}

TEST(ModbusRegisterGrouping, GroupsInputStatusBitsAndAppliesDeviceBase)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_BOOL));
    items.push_back(MakeItem(1, ModbusBitfieldType::MBT_BOOL));
    items.push_back(MakeItem(4, ModbusBitfieldType::MBT_BOOL));
    items.push_back(MakeItem(8, ModbusBitfieldType::MBT_BOOL));
    items.push_back(MakeItem(9, ModbusBitfieldType::MBT_BOOL));

    std::vector<std::pair<uint16_t, uint16_t>> calls;
    const auto result = ReadGroupedModbusBits(items, kBranchA,
        [&calls](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint8_t>>
        {
            calls.push_back({ offset, count });
            if(offset == 10000)
                return std::vector<uint8_t>{ 0b00000010 };
            if(offset == 10004)
                return std::vector<uint8_t>{ 0b00000001 };
            return std::vector<uint8_t>{ 0b00000011 };
        }, 10000);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(calls, (std::vector<std::pair<uint16_t, uint16_t>>{ { 10000, 2 }, { 10004, 1 }, { 10008, 2 } }));
    EXPECT_EQ(result->values, (std::map<size_t, uint8_t>{ { 0, 0 }, { 1, 1 }, { 4, 1 }, { 8, 1 }, { 9, 1 } }));
}

TEST(ModbusRegisterGrouping, EmptyInputStatusConfigurationPerformsNoReads)
{
    ModbusItemType items;
    size_t read_count = 0;

    const auto result = ReadGroupedModbusBits(items, kBranchA,
        [&read_count](uint16_t, uint16_t) -> std::optional<std::vector<uint8_t>>
        {
            read_count++;
            return std::vector<uint8_t>{};
        }, 10000);

    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->values.empty());
    EXPECT_EQ(result->read_count, 0);
    EXPECT_EQ(read_count, 0);
}

TEST(ModbusRegisterGrouping, SplitsLongBitRangesAndKeepsChunkOffsets)
{
    ModbusItemType items;
    items.push_back(MakeItem(0, ModbusBitfieldType::MBT_BOOL));
    items.back()->m_RegisterSize = 2001;
    std::vector<std::pair<uint16_t, uint16_t>> calls;
    const auto result = ReadGroupedModbusBits(items, kBranchA,
        [&](uint16_t offset, uint16_t count) -> std::optional<std::vector<uint8_t>>
        {
            calls.emplace_back(offset, count);
            return std::vector<uint8_t>((count + 7) / 8, offset == 3000 ? 0x01 : 0x00);
        }, 1000);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(calls, (std::vector<std::pair<uint16_t, uint16_t>>{ { 1000, 2000 }, { 3000, 1 } }));
    EXPECT_EQ(result->values.at(1999), 0);
    EXPECT_EQ(result->values.at(2000), 1);
}

TEST(ModbusRegisterGrouping, FailsInputStatusReadWhenPackedResponseIsTooShort)
{
    ModbusItemType items;
    for(size_t offset = 0; offset < 9; offset++)
        items.push_back(MakeItem(offset, ModbusBitfieldType::MBT_BOOL));

    const auto result = ReadGroupedModbusBits(items, kBranchA,
        [](uint16_t, uint16_t) -> std::optional<std::vector<uint8_t>>
        {
            return std::vector<uint8_t>{ 0xFF };
        });

    EXPECT_FALSE(result.has_value());
}


