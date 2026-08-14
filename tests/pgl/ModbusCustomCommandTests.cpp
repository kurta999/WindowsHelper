#include <gtest/gtest.h>

#include "ModbusCustomCommand.hpp"

TEST(ModbusCustomCommand, ParsesSeparatedHexBytes)
{
    const auto parsed = modbus_custom_command::ParseHexBytes("00 0D,00:00;00 06 01 03 00 00 00 0A");

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, (std::vector<uint8_t>{
        0x00, 0x0D, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A,
    }));
}

TEST(ModbusCustomCommand, ParsesCompactHexBytes)
{
    const auto parsed = modbus_custom_command::ParseHexBytes("000D0000000601030000000A");

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, (std::vector<uint8_t>{
        0x00, 0x0D, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A,
    }));
}

TEST(ModbusCustomCommand, ParsesPrefixedHexBytes)
{
    const auto parsed = modbus_custom_command::ParseHexBytes("0x01 0X03 0x000A");

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, (std::vector<uint8_t>{ 0x01, 0x03, 0x00, 0x0A }));
}

TEST(ModbusCustomCommand, RejectsEmptyInput)
{
    const auto parsed = modbus_custom_command::ParseHexBytes(" , : ; ");

    EXPECT_FALSE(parsed.has_value());
}

TEST(ModbusCustomCommand, RejectsInvalidHexToken)
{
    const auto parsed = modbus_custom_command::ParseHexBytes("01 0G");

    EXPECT_FALSE(parsed.has_value());
}

TEST(ModbusCustomCommand, RejectsOddLengthCompactHex)
{
    const auto parsed = modbus_custom_command::ParseHexBytes("123");

    EXPECT_FALSE(parsed.has_value());
}

TEST(ModbusCustomCommand, AppendsRtuCrc)
{
    std::vector<uint8_t> frame{ 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A };

    modbus_custom_command::AppendCheck(frame, modbus_custom_command::CheckType::Crc);

    EXPECT_EQ(frame, (std::vector<uint8_t>{ 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A, 0xC5, 0xCD }));
}

TEST(ModbusCustomCommand, AppendsLrc)
{
    std::vector<uint8_t> frame{ 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A };

    modbus_custom_command::AppendCheck(frame, modbus_custom_command::CheckType::Lrc);

    EXPECT_EQ(frame, (std::vector<uint8_t>{ 0x01, 0x03, 0x00, 0x00, 0x00, 0x0A, 0xF2 }));
}

TEST(ModbusCustomCommand, FormatsUppercaseTwoDigitHex)
{
    EXPECT_EQ(modbus_custom_command::FormatHexBytes({ 0x00, 0x0D, 0xA5, 0xFF }), "00 0D A5 FF");
}


