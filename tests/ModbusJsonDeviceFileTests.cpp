#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "ModbusJsonPersistence.hpp"
#include "ModbusRegisterEditor.hpp"

namespace
{
std::filesystem::path MakeTempDir()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path dir = std::filesystem::temp_directory_path() / ("pgl_modbus_json_tests_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    return dir;
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void WriteText(const std::filesystem::path& path, const std::string& content)
{
    std::ofstream out(path);
    out << content;
}

std::unique_ptr<ModbusItem> Item(const std::string& name, size_t offset, ModbusBitfieldType type = ModbusBitfieldType::MBT_UI16)
{
    auto item = std::make_unique<ModbusItem>(name, 0, offset, type, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    item->branches = 8;
    return item;
}

std::vector<size_t> Offsets(const ModbusItemType& items)
{
    std::vector<size_t> offsets;
    for(const auto& item : items)
        offsets.push_back(item->m_Offset);
    return offsets;
}

constexpr uint32_t PGL_NEW_BRANCH = 8;
}

TEST(ModbusJsonPersistence, LoadsRegisterArraysAndPglOffsetsFromJson)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    WriteText(path, R"json({
        "Settings": { "default_slave_id": 17 },
        "PGL-NEW": {
            "coils": [
                { "name": "coil_a", "offset": 0, "type": "bool" }
            ],
            "input status": [
                { "name": "forced_bit", "offset": 5, "size": 4, "type": "float" }
            ],
            "input registers": [
                { "name": "freq", "offset": 0, "type": "float", "float_precision": 4 }
            ],
            "holding registers": [
                { "name": "a", "offset": 0, "type": "uint16_t" },
                { "name": "unused", "offset": 1, "type": "uint16_t", "is_unused": true },
                { "name": "bad", "offset": 2, "type": "not_supported" },
                { "name": "b", "offset": 1, "type": "uint32_t", "byte_order": "big_endian_byte_swap",
                  "conditional_colors": [
                    { "comparison": "greater_than_or_equal_to", "value": 100, "color": "green", "background_color": "black" }
                  ] }
            ]
        }
    })json");

    uint8_t slave_id = 1;
    NumModbusEntries num_entries;
    ModbusItemType coils;
    ModbusItemType input_status;
    ModbusItemType holding;
    ModbusItemType input;

    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, slave_id, coils, input_status, holding, input, num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    EXPECT_EQ(slave_id, 17);
    EXPECT_EQ(num_entries.coilsOffset, 0);
    EXPECT_EQ(num_entries.inputStatusOffset, 0);
    EXPECT_EQ(num_entries.inputOffset, 0);
    EXPECT_EQ(num_entries.holdingOffset, 0);
    ASSERT_EQ(input_status.size(), 1);
    EXPECT_EQ(input_status[0]->m_Type, ModbusBitfieldType::MBT_BOOL);
    EXPECT_EQ(input_status[0]->GetSize(), 1);
    EXPECT_EQ(num_entries.inputStatus, 6);
    ASSERT_EQ(holding.size(), 2);
    EXPECT_EQ(holding[0]->m_Name, "a");
    EXPECT_EQ(holding[1]->m_Name, "b");
    EXPECT_EQ(holding[1]->m_NetworkByteOrder, ModbusRegisterByteOrder::BigEndianByteSwap);
    EXPECT_EQ(holding[1]->m_ConditionalColors[0].comparison, ModbusConditionalColorComparison::GreaterThanOrEqualTo);
    EXPECT_EQ(holding[1]->m_ConditionalColors[0].value, 100.0);
    EXPECT_EQ(holding[1]->m_ConditionalColors[0].color, 0x33FF33);
    EXPECT_EQ(holding[1]->m_ConditionalColors[0].background_color, 0x000000);
    ASSERT_EQ(input.size(), 1);
    EXPECT_EQ(input[0]->m_FloatPrecision, 4);
    EXPECT_EQ(num_entries.holdingRegisters, 3);
    EXPECT_EQ(num_entries.inputRegisters, 2);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, ListsJsonDevicesAndAppliesCdmrRegisterBases)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    WriteText(path, R"json({
        "Settings": { "default_slave_id": 3 },
        "PGL-NEW": {
            "input registers": [],
            "holding registers": []
        },
        "CDMRE-Connect": {
            "input status": [ { "name": "bit", "offset": 7, "size": 2, "type": "uint16_t" } ],
            "input registers": [ { "name": "in", "offset": 2, "type": "uint16_t" } ],
            "holding registers": [ { "name": "hold", "offset": 4, "type": "uint16_t" } ]
        },
        "CDMRN-Connect": {
            "input status": [],
            "input registers": [],
            "holding registers": []
        }
    })json");

    EXPECT_EQ(modbus_json::LoadDeviceNames(path), (std::vector<std::string>{ "PGL", "CDMRE", "CDMRN" }));

    uint8_t slave_id = 1;
    NumModbusEntries num_entries;
    ModbusItemType coils;
    ModbusItemType input_status;
    ModbusItemType holding;
    ModbusItemType input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, slave_id, coils, input_status, holding, input,
        num_entries, 1, "CDMRE-Connect"));

    EXPECT_EQ(num_entries.holdingOffset, 40000);
    EXPECT_EQ(num_entries.inputOffset, 30000);
    EXPECT_EQ(num_entries.inputStatusOffset, 10000);
    ASSERT_EQ(holding.size(), 1);
    ASSERT_EQ(input.size(), 1);
    ASSERT_EQ(input_status.size(), 1);
    EXPECT_EQ(input_status[0]->m_Type, ModbusBitfieldType::MBT_BOOL);
    EXPECT_EQ(num_entries.inputStatus, 8);
    EXPECT_EQ(holding[0]->m_Offset, 4);
    EXPECT_EQ(input[0]->m_Offset, 2);

    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, slave_id, coils, input_status, holding, input,
        num_entries, 2, "CDMRN-Connect"));
    EXPECT_EQ(num_entries.holdingOffset, 40000);
    EXPECT_EQ(num_entries.inputOffset, 30000);
    EXPECT_EQ(num_entries.inputStatusOffset, 10000);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, PreservesExplicitRegisterSpanUsedByInputBlockReads)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    WriteText(path, R"json({
        "Settings": { "default_slave_id": 1 },
        "CDMRE-Connect": {
            "input status": [],
            "input registers": [
                { "name": "LastErrorID", "offset": 1052, "size": 1, "type": "uint16_t" },
                { "name": "LastErrorID_Extra", "offset": 1053, "size": 65, "type": "uint16_t" }
            ],
            "holding registers": []
        }
    })json");

    uint8_t slave_id = 1;
    NumModbusEntries num_entries;
    ModbusItemType coils;
    ModbusItemType input_status;
    ModbusItemType holding;
    ModbusItemType input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, slave_id, coils, input_status, holding, input,
        num_entries, 1, "CDMRE-Connect"));

    ASSERT_EQ(input.size(), 2);
    EXPECT_EQ(input[0]->GetSize(), 1);
    EXPECT_EQ(input[1]->GetSize(), 65);
    EXPECT_EQ(num_entries.inputRegisters, 1118);

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, coils, input_status, holding, input, "CDMRE-Connect", false));
    ModbusItemType reloaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, slave_id, coils, input_status, holding, reloaded_input,
        num_entries, 1, "CDMRE-Connect"));
    ASSERT_EQ(reloaded_input.size(), 2);
    EXPECT_EQ(reloaded_input[1]->GetSize(), 65);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesAndReloadsRegisterByteOrder)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 2;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("byte_ordered", 0, ModbusBitfieldType::MBT_FLOAT));
    holding.back()->m_NetworkByteOrder = ModbusRegisterByteOrder::LittleEndianByteSwap;

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));
    EXPECT_NE(ReadText(path).find("\"byte_order\": \"little_endian_byte_swap\""), std::string::npos);

    uint8_t loaded_slave_id = 0;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    ASSERT_EQ(loaded_holding.size(), 1);
    EXPECT_EQ(loaded_holding[0]->m_NetworkByteOrder, ModbusRegisterByteOrder::LittleEndianByteSwap);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesAndReloadsConditionalColors)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 2;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("colored", 0, ModbusBitfieldType::MBT_UI16));
    holding.back()->m_ConditionalColors[0].comparison = ModbusConditionalColorComparison::LessThanOrEqualTo;
    holding.back()->m_ConditionalColors[0].value = 0.0;
    holding.back()->m_ConditionalColors[0].color = 0xFF0000;
    holding.back()->m_ConditionalColors[0].background_color = 0x000000;

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));
    EXPECT_NE(ReadText(path).find("\"conditional_colors\""), std::string::npos);

    uint8_t loaded_slave_id = 0;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    ASSERT_EQ(loaded_holding.size(), 1);
    EXPECT_EQ(loaded_holding[0]->m_ConditionalColors[0].comparison, ModbusConditionalColorComparison::LessThanOrEqualTo);
    EXPECT_EQ(loaded_holding[0]->m_ConditionalColors[0].value, 0.0);
    EXPECT_EQ(loaded_holding[0]->m_ConditionalColors[0].color, 0xFF0000);
    EXPECT_EQ(loaded_holding[0]->m_ConditionalColors[0].background_color, 0x000000);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesAndReloadsScaling)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 2;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("scaled", 0, ModbusBitfieldType::MBT_UI16));
    holding.back()->m_ValueScaling.enabled = true;
    holding.back()->m_ValueScaling.x1 = 0.0;
    holding.back()->m_ValueScaling.y1 = 0.0;
    holding.back()->m_ValueScaling.x2 = 65535.0;
    holding.back()->m_ValueScaling.y2 = 6553.5;
    holding.back()->m_ValueScaling.precision = 1;

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));
    EXPECT_NE(ReadText(path).find("\"scaling\""), std::string::npos);

    uint8_t loaded_slave_id = 0;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    ASSERT_EQ(loaded_holding.size(), 1);
    EXPECT_TRUE(loaded_holding[0]->m_ValueScaling.enabled);
    EXPECT_DOUBLE_EQ(loaded_holding[0]->m_ValueScaling.x1, 0.0);
    EXPECT_DOUBLE_EQ(loaded_holding[0]->m_ValueScaling.y1, 0.0);
    EXPECT_DOUBLE_EQ(loaded_holding[0]->m_ValueScaling.x2, 65535.0);
    EXPECT_DOUBLE_EQ(loaded_holding[0]->m_ValueScaling.y2, 6553.5);
    EXPECT_EQ(loaded_holding[0]->m_ValueScaling.precision, 1);

    loaded_holding[0]->m_Value.SetInteger(32767);
    EXPECT_NEAR(GetModbusItemDisplayNumericValue(*loaded_holding[0]), 3276.7, 0.1);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesAndReloadsFloatingPointPrecision)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 2;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("precise_float", 0, ModbusBitfieldType::MBT_FLOAT));
    holding.back()->m_FloatPrecision = 5;
    holding.push_back(Item("precise_double", 2, ModbusBitfieldType::MBT_DOUBLE));
    holding.back()->m_FloatPrecision = 6;

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));
    EXPECT_NE(ReadText(path).find("\"float_precision\": \"5\""), std::string::npos);
    EXPECT_NE(ReadText(path).find("\"float_precision\": \"6\""), std::string::npos);
    EXPECT_NE(ReadText(path).find("\"size\": \"4\""), std::string::npos);

    uint8_t loaded_slave_id = 0;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    ASSERT_EQ(loaded_holding.size(), 2);
    EXPECT_EQ(loaded_holding[0]->m_FloatPrecision, 5);
    EXPECT_EQ(loaded_holding[1]->m_Type, ModbusBitfieldType::MBT_DOUBLE);
    EXPECT_EQ(loaded_holding[1]->GetSize(), 4);
    EXPECT_EQ(loaded_holding[1]->m_FloatPrecision, 6);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesAndReloads64BitIntegerSize)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 2;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("wide_unsigned", 0, ModbusBitfieldType::MBT_UI64));
    holding.push_back(Item("wide_signed", 4, ModbusBitfieldType::MBT_I64));

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));
    EXPECT_NE(ReadText(path).find("\"type\": \"uint64_t\""), std::string::npos);
    EXPECT_NE(ReadText(path).find("\"type\": \"int64_t\""), std::string::npos);
    EXPECT_NE(ReadText(path).find("\"size\": \"4\""), std::string::npos);

    uint8_t loaded_slave_id = 0;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    ASSERT_EQ(loaded_holding.size(), 2);
    EXPECT_EQ(loaded_holding[0]->m_Type, ModbusBitfieldType::MBT_UI64);
    EXPECT_EQ(loaded_holding[0]->GetSize(), 4);
    EXPECT_EQ(loaded_holding[1]->m_Type, ModbusBitfieldType::MBT_I64);
    EXPECT_EQ(loaded_holding[1]->GetSize(), 4);
    EXPECT_EQ(loaded_num_entries.holdingRegisters, 8);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SaveBacksUpExistingJsonBeforeOverwrite)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    WriteText(path, R"json({ "original": true })json");

    uint8_t slave_id = 5;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("edited", 4));

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", true));

    const std::filesystem::path backup = dir / "device (1).json";
    ASSERT_TRUE(std::filesystem::exists(backup));
    EXPECT_NE(ReadText(backup).find("\"original\""), std::string::npos);
    EXPECT_NE(ReadText(path).find("\"edited\""), std::string::npos);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SaveUpdatesSelectedDeviceWithoutDroppingOtherDevicesOrSettings)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    WriteText(path, R"json({
        "Settings": { "default_ip": "192.168.0.21", "default_slave_id": 1, "port": 1502 },
        "PGL-NEW": { "input status": [], "input registers": [], "holding registers": [] },
        "CDMRE-Connect": {
            "input status": [],
            "input registers": [ { "name": "keep_me", "offset": 7, "size": 1, "type": "uint16_t" } ],
            "holding registers": []
        }
    })json");

    uint8_t slave_id = 9;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("updated", 4));
    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));

    boost::property_tree::ptree saved;
    boost::property_tree::read_json(path.generic_string(), saved);
    EXPECT_EQ(saved.get<std::string>("Settings.default_ip"), "192.168.0.21");
    EXPECT_EQ(saved.get<uint16_t>("Settings.default_slave_id"), 9);
    EXPECT_EQ(saved.get<uint16_t>("Settings.port"), 1502);
    EXPECT_TRUE(saved.get_child_optional("CDMRE-Connect").has_value());
    const auto& cdmre_input = saved.get_child("CDMRE-Connect.input registers");
    const auto& pgl_holding = saved.get_child("PGL-NEW.holding registers");
    ASSERT_FALSE(cdmre_input.empty());
    ASSERT_FALSE(pgl_holding.empty());
    EXPECT_EQ(cdmre_input.front().second.get<std::string>("name"), "keep_me");
    EXPECT_EQ(pgl_holding.front().second.get<std::string>("name"), "updated");

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SaveUsesNextBackupIndexWhenFirstBackupExists)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";
    const std::filesystem::path first_backup = dir / "device (1).json";
    const std::string existing_backup = R"json({ "old_backup": true })json";
    WriteText(path, R"json({ "current": true })json");
    WriteText(first_backup, existing_backup);

    uint8_t slave_id = 1;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("new_current", 0));

    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", true));

    EXPECT_EQ(ReadText(first_backup), existing_backup);
    const std::filesystem::path second_backup = dir / "device (2).json";
    ASSERT_TRUE(std::filesystem::exists(second_backup));
    EXPECT_NE(ReadText(second_backup).find("\"current\""), std::string::npos);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesInsertedRegisterAndReflowedOffsets)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 9;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("a", 0));
    holding.push_back(Item("b", 1));
    holding.push_back(Item("c", 2));

    const ModbusRegisterEditResult edit_result = EditModbusRegisterLayout(holding, 0, ModbusRegisterEditAction::InsertAfter);
    ASSERT_TRUE(edit_result.success);
    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));

    uint8_t loaded_slave_id = 1;
    NumModbusEntries loaded_num_entries;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));

    EXPECT_EQ(loaded_slave_id, 9);
    ASSERT_EQ(loaded_holding.size(), 4);
    EXPECT_EQ(loaded_holding[1]->m_Name, "new_register");
    EXPECT_EQ(Offsets(loaded_holding), (std::vector<size_t>{ 0, 1, 2, 3 }));
    EXPECT_EQ(loaded_num_entries.holdingRegisters, 4);

    std::filesystem::remove_all(dir);
}

TEST(ModbusJsonPersistence, SavesMovedRegisterAndCanReloadFromBackupOriginal)
{
    const std::filesystem::path dir = MakeTempDir();
    const std::filesystem::path path = dir / "device.json";

    uint8_t slave_id = 3;
    ModbusItemType empty;
    ModbusItemType holding;
    holding.push_back(Item("a", 0));
    holding.push_back(Item("b", 1, ModbusBitfieldType::MBT_UI32));
    holding.push_back(Item("c", 3));
    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", false));

    const ModbusRegisterEditResult edit_result = EditModbusRegisterLayout(holding, 0, ModbusRegisterEditAction::MoveDown);
    ASSERT_TRUE(edit_result.success);
    ASSERT_TRUE(modbus_json::SaveDeviceFile(path, slave_id, empty, empty, holding, empty, "PGL-NEW", true));

    NumModbusEntries loaded_num_entries;
    uint8_t loaded_slave_id = 0;
    ModbusItemType loaded_coils;
    ModbusItemType loaded_input_status;
    ModbusItemType loaded_holding;
    ModbusItemType loaded_input;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(path, loaded_slave_id, loaded_coils, loaded_input_status, loaded_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));
    ASSERT_EQ(loaded_holding.size(), 3);
    EXPECT_EQ(loaded_holding[0]->m_Name, "b");
    EXPECT_EQ(Offsets(loaded_holding), (std::vector<size_t>{ 0, 2, 3 }));

    ModbusItemType backup_holding;
    ASSERT_TRUE(modbus_json::LoadDeviceFile(dir / "device (1).json", loaded_slave_id, loaded_coils, loaded_input_status, backup_holding, loaded_input,
        loaded_num_entries, PGL_NEW_BRANCH, "PGL-NEW"));
    ASSERT_EQ(backup_holding.size(), 3);
    EXPECT_EQ(backup_holding[0]->m_Name, "a");
    EXPECT_EQ(Offsets(backup_holding), (std::vector<size_t>{ 0, 1, 3 }));

    std::filesystem::remove_all(dir);
}


