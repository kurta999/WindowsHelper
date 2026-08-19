#include <gtest/gtest.h>

#include "ModbusRegisterValueCodec.hpp"

TEST(ModbusRegisterValueCodec, DefaultOrderPreservesCurrentBehavior)
{
    EXPECT_EQ(DecodeModbusRegister16(0x1234, ModbusRegisterByteOrder::Default), 0x1234);
    EXPECT_EQ(DecodeModbusRegister32(0x1122, 0x3344, ModbusRegisterByteOrder::Default), 0x33441122u);
    EXPECT_EQ(DecodeModbusRegister64(0x1122, 0x3344, 0x5566, 0x7788, ModbusRegisterByteOrder::Default), 0x7788556633441122ull);
}

TEST(ModbusRegisterValueCodec, DecodesAllFourWordAndByteOrders)
{
    EXPECT_EQ(DecodeModbusRegister32(0x1122, 0x3344, ModbusRegisterByteOrder::BigEndian), 0x11223344u);
    EXPECT_EQ(DecodeModbusRegister32(0x1122, 0x3344, ModbusRegisterByteOrder::LittleEndian), 0x33441122u);
    EXPECT_EQ(DecodeModbusRegister32(0x1122, 0x3344, ModbusRegisterByteOrder::BigEndianByteSwap), 0x22114433u);
    EXPECT_EQ(DecodeModbusRegister32(0x1122, 0x3344, ModbusRegisterByteOrder::LittleEndianByteSwap), 0x44332211u);
}

TEST(ModbusRegisterValueCodec, DecodesTwoByteLittleEndianAsByteSwappedWord)
{
    EXPECT_EQ(DecodeModbusRegister16(0x1234, ModbusRegisterByteOrder::BigEndian), 0x1234);
    EXPECT_EQ(DecodeModbusRegister16(0x1234, ModbusRegisterByteOrder::LittleEndian), 0x3412);
}

TEST(ModbusRegisterValueCodec, EncodeMirrorsDecodeForAllFourByteOrders)
{
    constexpr uint32_t raw = 0x11223344;
    for(const ModbusRegisterByteOrder order : {
        ModbusRegisterByteOrder::BigEndian,
        ModbusRegisterByteOrder::LittleEndian,
        ModbusRegisterByteOrder::BigEndianByteSwap,
        ModbusRegisterByteOrder::LittleEndianByteSwap,
    })
    {
        const auto words = EncodeModbusRegister32(raw, order);
        EXPECT_EQ(DecodeModbusRegister32(words[0], words[1], order), raw);
    }
}

TEST(ModbusRegisterValueCodec, EncodesAndDecodes64BitValuesForAllByteOrders)
{
    constexpr uint64_t raw = 0x1122334455667788ull;
    for(const ModbusRegisterByteOrder order : {
        ModbusRegisterByteOrder::BigEndian,
        ModbusRegisterByteOrder::LittleEndian,
        ModbusRegisterByteOrder::BigEndianByteSwap,
        ModbusRegisterByteOrder::LittleEndianByteSwap,
    })
    {
        const auto words = EncodeModbusRegister64(raw, order);
        EXPECT_EQ(DecodeModbusRegister64(words[0], words[1], words[2], words[3], order), raw);
    }
}

TEST(ModbusRegisterValueCodec, EncodesAndDecodesDoubleValues)
{
    ModbusItem item("double", 0, 0, ModbusBitfieldType::MBT_DOUBLE, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    item.m_NetworkByteOrder = ModbusRegisterByteOrder::LittleEndianByteSwap;

    const std::vector<uint16_t> words = EncodeModbusRegisterDoubleValue(item, 123.456);
    ASSERT_EQ(words.size(), 4);
    EXPECT_DOUBLE_EQ(DecodeModbusRegisterDouble(words[0], words[1], words[2], words[3], item.m_NetworkByteOrder), 123.456);
}

TEST(ModbusRegisterValueCodec, EncodesUnsignedAndSigned64BitRegisterValues)
{
    ModbusItem unsigned_item("u64", 0, 0, ModbusBitfieldType::MBT_UI64, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    unsigned_item.m_NetworkByteOrder = ModbusRegisterByteOrder::BigEndianByteSwap;

    const std::vector<uint16_t> unsigned_words = EncodeModbusRegisterValue(unsigned_item, 0x1122334455667788ull);
    ASSERT_EQ(unsigned_words.size(), 4);
    EXPECT_EQ(DecodeModbusRegister64(unsigned_words[0], unsigned_words[1], unsigned_words[2], unsigned_words[3],
        unsigned_item.m_NetworkByteOrder), 0x1122334455667788ull);

    ModbusItem signed_item("i64", 0, 0, ModbusBitfieldType::MBT_I64, ModbusValueFormat::MVF_DEC, "", 0, 0, 0);
    signed_item.m_NetworkByteOrder = ModbusRegisterByteOrder::LittleEndianByteSwap;

    const uint64_t signed_raw = static_cast<uint64_t>(int64_t{ -1234567890123 });
    const std::vector<uint16_t> signed_words = EncodeModbusRegisterValue(signed_item, signed_raw);
    ASSERT_EQ(signed_words.size(), 4);
    EXPECT_EQ(DecodeModbusRegister64(signed_words[0], signed_words[1], signed_words[2], signed_words[3],
        signed_item.m_NetworkByteOrder), signed_raw);
}


