#include <gtest/gtest.h>

#include "ModbusRegisterEditor.hpp"

namespace
{
std::unique_ptr<ModbusItem> Item(const std::string& name, size_t offset, ModbusBitfieldType type = ModbusBitfieldType::MBT_UI16)
{
    auto item = std::make_unique<ModbusItem>(name, 0, offset, type, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    item->branches = 1;
    return item;
}

std::vector<std::pair<std::string, size_t>> NamesAndOffsets(const ModbusItemType& items)
{
    std::vector<std::pair<std::string, size_t>> result;
    for(const auto& item : items)
        result.push_back({ item->m_Name, item->m_Offset });
    return result;
}
}

TEST(ModbusRegisterEditor, MoveUpSwapsWithinGroupAndReflowsVariableSizes)
{
    ModbusItemType items;
    items.push_back(Item("a", 0, ModbusBitfieldType::MBT_UI32));
    items.push_back(Item("b", 2, ModbusBitfieldType::MBT_UI16));
    items.push_back(Item("c", 3, ModbusBitfieldType::MBT_FLOAT));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 2, ModbusRegisterEditAction::MoveUp);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(result.selected_index, 1);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "c", 2 },
        { "b", 4 },
    }));
}

TEST(ModbusRegisterEditor, MoveDownSwapsWithinGroupAndReflowsOffsets)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1, ModbusBitfieldType::MBT_UI32));
    items.push_back(Item("c", 3));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 0, ModbusRegisterEditAction::MoveDown);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(result.selected_index, 1);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "b", 0 },
        { "a", 2 },
        { "c", 3 },
    }));
}

TEST(ModbusRegisterEditor, MoveUpAtGroupStartIsRejected)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("next_group", 5));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 0, ModbusRegisterEditAction::MoveUp);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "next_group", 5 },
    }));
}

TEST(ModbusRegisterEditor, MoveDownAtGroupEndIsRejected)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("next_group", 5));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 1, ModbusRegisterEditAction::MoveDown);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "next_group", 5 },
    }));
}

TEST(ModbusRegisterEditor, DeleteClosesGapWithinCurrentGroupOnly)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1, ModbusBitfieldType::MBT_UI32));
    items.push_back(Item("c", 3));
    items.push_back(Item("next_group", 10));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 1, ModbusRegisterEditAction::Delete);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(result.selected_index, 1);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "c", 1 },
        { "next_group", 10 },
    }));
}

TEST(ModbusRegisterEditor, DeleteOnlyItemInGroupDoesNotMoveNextGroup)
{
    ModbusItemType items;
    items.push_back(Item("group_1", 0));
    items.push_back(Item("group_2", 10));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 0, ModbusRegisterEditAction::Delete);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "group_2", 10 },
    }));
}

TEST(ModbusRegisterEditor, InsertAfterSelectedShiftsUpcomingRegistersInSameGroup)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("c", 2));
    items.push_back(Item("next_group", 10));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 0, ModbusRegisterEditAction::InsertAfter);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(result.selected_index, 1);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "new_register", 1 },
        { "b", 2 },
        { "c", 3 },
        { "next_group", 10 },
    }));
    EXPECT_EQ(GetModbusRegisterCount(items), 11);
}

TEST(ModbusRegisterEditor, InsertThatReachesNextGroupIsRejectedAndRolledBack)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("next_group", 3));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 1, ModbusRegisterEditAction::InsertAfter);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "next_group", 3 },
    }));
}

TEST(ModbusRegisterEditor, PreExistingOverlapIsRejected)
{
    ModbusItemType items;
    items.push_back(Item("a", 0, ModbusBitfieldType::MBT_UI32));
    items.push_back(Item("b", 1));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 1, ModbusRegisterEditAction::MoveUp);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
    }));
}

TEST(ModbusRegisterEditor, InvalidSelectionIsRejected)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));

    const ModbusRegisterEditResult result = EditModbusRegisterLayout(items, 4, ModbusRegisterEditAction::Delete);

    EXPECT_FALSE(result.success);
}

TEST(ModbusRegisterEditor, ChangeTypeToLargerRegisterReflowsCurrentGroup)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("c", 2));
    items.push_back(Item("next_group", 10));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 1, ModbusBitfieldType::MBT_FLOAT);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(items[1]->m_Type, ModbusBitfieldType::MBT_FLOAT);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "c", 3 },
        { "next_group", 10 },
    }));
}

TEST(ModbusRegisterEditor, ChangeTypeToSmallerRegisterClosesGap)
{
    ModbusItemType items;
    items.push_back(Item("a", 0, ModbusBitfieldType::MBT_FLOAT));
    items.push_back(Item("b", 2));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 0, ModbusBitfieldType::MBT_UI16);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(items[0]->m_Type, ModbusBitfieldType::MBT_UI16);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
    }));
}

TEST(ModbusRegisterEditor, ChangeTypeRejectedWhenItReachesNextGroup)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("next_group", 3));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 1, ModbusBitfieldType::MBT_FLOAT);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(items[1]->m_Type, ModbusBitfieldType::MBT_UI16);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "next_group", 3 },
    }));
}

TEST(ModbusRegisterEditor, ChangeTypeToDoubleUsesFourRegisters)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("c", 2));
    items.push_back(Item("next_group", 10));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 1, ModbusBitfieldType::MBT_DOUBLE);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(items[1]->m_Type, ModbusBitfieldType::MBT_DOUBLE);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "c", 5 },
        { "next_group", 10 },
    }));
}

TEST(ModbusRegisterEditor, ChangeTypeTo64BitIntegerUsesFourRegisters)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));
    items.push_back(Item("b", 1));
    items.push_back(Item("c", 2));
    items.push_back(Item("next_group", 10));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 1, ModbusBitfieldType::MBT_I64);

    ASSERT_TRUE(result.success);
    EXPECT_EQ(items[1]->m_Type, ModbusBitfieldType::MBT_I64);
    EXPECT_EQ(NamesAndOffsets(items), (std::vector<std::pair<std::string, size_t>>{
        { "a", 0 },
        { "b", 1 },
        { "c", 5 },
        { "next_group", 10 },
    }));
}

TEST(ModbusRegisterEditor, UnsupportedLiveTypeChangeIsRejected)
{
    ModbusItemType items;
    items.push_back(Item("a", 0));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 0, ModbusBitfieldType::MBT_STRING);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(items[0]->m_Type, ModbusBitfieldType::MBT_UI16);
}

TEST(ModbusRegisterEditor, BitFieldTypeCannotBeChanged)
{
    ModbusItemType items;
    items.push_back(Item("bit", 0, ModbusBitfieldType::MBT_BOOL));

    const ModbusRegisterEditResult result = ChangeModbusRegisterType(items, 0, ModbusBitfieldType::MBT_UI16);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(items[0]->m_Type, ModbusBitfieldType::MBT_BOOL);
}


