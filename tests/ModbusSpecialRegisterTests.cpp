#include <gtest/gtest.h>

#include "ModbusSpecialRegisters.hpp"

#include <vector>

/* The special-register block's layout lived inside a wxGrid method, indexed
   without a length check. These are the first tests it has ever had. */

namespace
{
// !\brief A block whose timestamp reads 2024.03.15 12:34:56.
std::vector<std::uint16_t> BlockWith(std::uint16_t error_id,
    std::vector<std::uint16_t> params = { 1, 2, 3, 4 })
{
    /* HHMMSS = 123456, DDMMYY = 150324, both split high-word-first. */
    std::vector<std::uint16_t> registers(modbus_special::kRecordRegisters, 0);
    constexpr std::uint32_t time_time = 123456;
    constexpr std::uint32_t time_date = 150324;
    registers[0] = static_cast<std::uint16_t>(time_time >> 16);
    registers[1] = static_cast<std::uint16_t>(time_time & 0xFFFF);
    registers[2] = static_cast<std::uint16_t>(time_date >> 16);
    registers[3] = static_cast<std::uint16_t>(time_date & 0xFFFF);
    for(size_t index = 0; index < params.size() && index < 4; ++index)
        registers[4 + index] = params[index];
    registers[8] = error_id;
    return registers;
}
}

TEST(ModbusSpecialRegisters, DecodesTheTimestampAndErrorFields)
{
    const auto record = modbus_special::Decode(BlockWith(7));
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->year, 2024);
    EXPECT_EQ(record->month, 3);
    EXPECT_EQ(record->day, 15);
    EXPECT_EQ(record->hour, 12);
    EXPECT_EQ(record->minute, 34);
    EXPECT_EQ(record->second, 56);
    EXPECT_EQ(record->error_id, 7);
    EXPECT_EQ(record->params, (std::array<std::uint16_t, 4>{ 1, 2, 3, 4 }));
}

TEST(ModbusSpecialRegisters, ABlockTooShortForARecordIsRefusedNotIndexed)
{
    /* The panel used to read registers[8] regardless of size. */
    std::vector<std::uint16_t> short_block(modbus_special::kRecordRegisters - 1, 0);
    EXPECT_FALSE(modbus_special::Decode(short_block).has_value());
    EXPECT_FALSE(modbus_special::Decode({}).has_value());
}

TEST(ModbusSpecialRegisters, ErrorOneHundredHasItsOwnName)
{
    const auto named = modbus_special::Decode(BlockWith(100));
    ASSERT_TRUE(named.has_value());
    EXPECT_EQ(modbus_special::FormatRecord(*named),
        "2024.03.15 12:34:56 - SpecialError1");

    const auto other = modbus_special::Decode(BlockWith(42));
    ASSERT_TRUE(other.has_value());
    EXPECT_EQ(modbus_special::FormatRecord(*other),
        "2024.03.15 12:34:56 - Error: 42 - 1, 2, 3, 4");
}
