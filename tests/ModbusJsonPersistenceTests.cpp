#include "TestFramework.hpp"

#include "ModbusJsonPersistence.hpp"

#include <chrono>
#include <filesystem>

namespace
{
class TemporaryModbusJson
{
public:
    TemporaryModbusJson()
        : path(std::filesystem::temp_directory_path() /
            ("WindowsHelper-Modbus-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()) + ".json")) {}

    ~TemporaryModbusJson()
    {
        std::error_code error;
        std::filesystem::remove(path, error);
        std::filesystem::remove(path.parent_path() /
            (path.stem().generic_string() + " (1)" + path.extension().generic_string()), error);
    }

    std::filesystem::path path;
};

std::unique_ptr<ModbusItem> PersistentRegister(const std::string& name, size_t offset,
    ModbusBitfieldType type)
{
    auto item = std::make_unique<ModbusItem>(name, uint8_t{2}, offset, type, MVF_DEC, "line 1\nline 2",
        -10, 100, 42);
    item->branches = 1;
    return item;
}
}

TEST_CASE(ModbusJsonPersistenceRoundTripsLayoutsAndPreservesDevices)
{
    TemporaryModbusJson json;
    ModbusItemType empty;
    ModbusItemType device_a_holding;
    auto item = PersistentRegister("energy", 7, MBT_DOUBLE);
    item->m_NetworkByteOrder = ModbusRegisterByteOrder::LittleEndianByteSwap;
    item->m_FloatPrecision = 6;
    item->m_ManualAddress = 107;
    item->m_color = 0x123456;
    item->m_ConditionalColors[0] = { ModbusConditionalColorComparison::GreaterThan, 50.0,
        0xFF0000, 0x000000 };
    device_a_holding.push_back(std::move(item));
    auto scaled_item = PersistentRegister("scaled current", 11, MBT_UI32);
    scaled_item->m_ValueScaling = { true, 0.0, 0.0, 1000.0, 100.0, 2 };
    device_a_holding.push_back(std::move(scaled_item));

    NumModbusEntries counts;
    counts.coilsOffset = 3;
    counts.inputStatusOffset = 100;
    counts.inputOffset = 300;
    counts.holdingOffset = 400;
    EXPECT_TRUE(modbus_json::SaveDeviceFile(json.path, 9, empty, empty, device_a_holding, empty,
        counts, "Device A", false));

    ModbusItemType device_b_holding;
    device_b_holding.push_back(PersistentRegister("status", 1, MBT_UI16));
    EXPECT_TRUE(modbus_json::SaveDeviceFile(json.path, 9, empty, empty, device_b_holding, empty,
        counts, "Device B", false));

    const auto devices = modbus_json::LoadDeviceNames(json.path);
    EXPECT_EQ(devices.size(), size_t{2});

    uint8_t slave_id = 1;
    ModbusItemType coils;
    ModbusItemType input_status;
    ModbusItemType holding;
    ModbusItemType input;
    NumModbusEntries loaded_counts;
    std::string loaded_device;
    EXPECT_TRUE(modbus_json::LoadDeviceFile(json.path, slave_id, coils, input_status, holding, input,
        loaded_counts, 1, "device-a", &loaded_device));
    EXPECT_EQ(slave_id, uint8_t{9});
    EXPECT_EQ(loaded_device, std::string("Device A"));
    ASSERT_EQ(holding.size(), size_t{2});
    EXPECT_EQ(holding[0]->m_Type, MBT_DOUBLE);
    EXPECT_EQ(holding[0]->m_NetworkByteOrder, ModbusRegisterByteOrder::LittleEndianByteSwap);
    EXPECT_EQ(holding[0]->m_FloatPrecision, uint8_t{6});
    EXPECT_EQ(holding[0]->m_ManualAddress, 107);
    EXPECT_EQ(holding[0]->m_ConditionalColors[0].comparison,
        ModbusConditionalColorComparison::GreaterThan);
    EXPECT_TRUE(holding[1]->m_ValueScaling.enabled);
    EXPECT_EQ(loaded_counts.holdingOffset, uint16_t{400});

    EXPECT_TRUE(modbus_json::SaveDeviceFile(json.path, slave_id, coils, input_status, holding, input,
        loaded_counts, loaded_device, true));
    const auto backup = json.path.parent_path() /
        (json.path.stem().generic_string() + " (1)" + json.path.extension().generic_string());
    EXPECT_TRUE(std::filesystem::exists(backup));
}
