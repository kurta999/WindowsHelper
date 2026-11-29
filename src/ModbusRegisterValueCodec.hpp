#pragma once

#include "interface/IModbusEntry.hpp"
#include "ModbusTypeTraits.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <vector>

inline ModbusRegisterByteOrder ResolveModbusRegisterByteOrder(ModbusBitfieldType type,
    ModbusRegisterByteOrder byte_order)
{
    if(byte_order != ModbusRegisterByteOrder::Default)
        return byte_order;
    /* Anything wider than one register defaults to little-endian word order. */
    if(modbus_types::Of(type).register_count > 1)
        return ModbusRegisterByteOrder::LittleEndian;
    return ModbusRegisterByteOrder::BigEndian;
}

inline uint16_t DecodeModbusRegister16(uint16_t word, ModbusRegisterByteOrder byte_order)
{
    return ResolveModbusRegisterByteOrder(MBT_UI16, byte_order) == ModbusRegisterByteOrder::LittleEndian
        ? std::byteswap(word) : word;
}

inline uint32_t DecodeModbusRegister32(uint16_t first, uint16_t second, ModbusRegisterByteOrder byte_order)
{
    switch(ResolveModbusRegisterByteOrder(MBT_UI32, byte_order))
    {
        case ModbusRegisterByteOrder::BigEndian: return (static_cast<uint32_t>(first) << 16) | second;
        case ModbusRegisterByteOrder::LittleEndian: return (static_cast<uint32_t>(second) << 16) | first;
        case ModbusRegisterByteOrder::BigEndianByteSwap:
            return (static_cast<uint32_t>(std::byteswap(first)) << 16) | std::byteswap(second);
        case ModbusRegisterByteOrder::LittleEndianByteSwap:
            return (static_cast<uint32_t>(std::byteswap(second)) << 16) | std::byteswap(first);
        case ModbusRegisterByteOrder::Default: break;
    }
    return (static_cast<uint32_t>(second) << 16) | first;
}

inline float DecodeModbusRegisterFloat(uint16_t first, uint16_t second, ModbusRegisterByteOrder byte_order)
{
    return std::bit_cast<float>(DecodeModbusRegister32(first, second, byte_order));
}

inline uint64_t DecodeModbusRegister64(uint16_t first, uint16_t second, uint16_t third,
    uint16_t fourth, ModbusRegisterByteOrder byte_order)
{
    switch(ResolveModbusRegisterByteOrder(MBT_DOUBLE, byte_order))
    {
        case ModbusRegisterByteOrder::BigEndian:
            return (static_cast<uint64_t>(first) << 48) | (static_cast<uint64_t>(second) << 32) |
                (static_cast<uint64_t>(third) << 16) | fourth;
        case ModbusRegisterByteOrder::LittleEndian:
            return (static_cast<uint64_t>(fourth) << 48) | (static_cast<uint64_t>(third) << 32) |
                (static_cast<uint64_t>(second) << 16) | first;
        case ModbusRegisterByteOrder::BigEndianByteSwap:
            return (static_cast<uint64_t>(std::byteswap(first)) << 48) |
                (static_cast<uint64_t>(std::byteswap(second)) << 32) |
                (static_cast<uint64_t>(std::byteswap(third)) << 16) | std::byteswap(fourth);
        case ModbusRegisterByteOrder::LittleEndianByteSwap:
            return (static_cast<uint64_t>(std::byteswap(fourth)) << 48) |
                (static_cast<uint64_t>(std::byteswap(third)) << 32) |
                (static_cast<uint64_t>(std::byteswap(second)) << 16) | std::byteswap(first);
        case ModbusRegisterByteOrder::Default: break;
    }
    return (static_cast<uint64_t>(fourth) << 48) | (static_cast<uint64_t>(third) << 32) |
        (static_cast<uint64_t>(second) << 16) | first;
}

inline double DecodeModbusRegisterDouble(uint16_t first, uint16_t second, uint16_t third,
    uint16_t fourth, ModbusRegisterByteOrder byte_order)
{
    return std::bit_cast<double>(DecodeModbusRegister64(first, second, third, fourth, byte_order));
}

inline std::array<uint16_t, 2> EncodeModbusRegister32(uint32_t raw, ModbusRegisterByteOrder byte_order)
{
    const uint16_t high = static_cast<uint16_t>(raw >> 16);
    const uint16_t low = static_cast<uint16_t>(raw);
    switch(ResolveModbusRegisterByteOrder(MBT_UI32, byte_order))
    {
        case ModbusRegisterByteOrder::BigEndian: return { high, low };
        case ModbusRegisterByteOrder::LittleEndian: return { low, high };
        case ModbusRegisterByteOrder::BigEndianByteSwap: return { std::byteswap(high), std::byteswap(low) };
        case ModbusRegisterByteOrder::LittleEndianByteSwap: return { std::byteswap(low), std::byteswap(high) };
        case ModbusRegisterByteOrder::Default: break;
    }
    return { low, high };
}

inline std::array<uint16_t, 4> EncodeModbusRegister64(uint64_t raw, ModbusRegisterByteOrder byte_order)
{
    const uint16_t w3 = static_cast<uint16_t>(raw >> 48);
    const uint16_t w2 = static_cast<uint16_t>(raw >> 32);
    const uint16_t w1 = static_cast<uint16_t>(raw >> 16);
    const uint16_t w0 = static_cast<uint16_t>(raw);
    switch(ResolveModbusRegisterByteOrder(MBT_DOUBLE, byte_order))
    {
        case ModbusRegisterByteOrder::BigEndian: return { w3, w2, w1, w0 };
        case ModbusRegisterByteOrder::LittleEndian: return { w0, w1, w2, w3 };
        case ModbusRegisterByteOrder::BigEndianByteSwap:
            return { std::byteswap(w3), std::byteswap(w2), std::byteswap(w1), std::byteswap(w0) };
        case ModbusRegisterByteOrder::LittleEndianByteSwap:
            return { std::byteswap(w0), std::byteswap(w1), std::byteswap(w2), std::byteswap(w3) };
        case ModbusRegisterByteOrder::Default: break;
    }
    return { w0, w1, w2, w3 };
}

inline uint16_t EncodeModbusRegister16(uint16_t raw, ModbusRegisterByteOrder byte_order)
{
    return ResolveModbusRegisterByteOrder(MBT_UI16, byte_order) == ModbusRegisterByteOrder::LittleEndian
        ? std::byteswap(raw) : raw;
}

inline std::vector<uint16_t> EncodeModbusRegisterValue(const ModbusItem& item, uint64_t value)
{
    if(item.m_Type == MBT_UI32 || item.m_Type == MBT_I32)
    {
        const auto words = EncodeModbusRegister32(static_cast<uint32_t>(value), item.m_NetworkByteOrder);
        return { words.begin(), words.end() };
    }
    if(item.m_Type == MBT_UI64 || item.m_Type == MBT_I64)
    {
        const auto words = EncodeModbusRegister64(value, item.m_NetworkByteOrder);
        return { words.begin(), words.end() };
    }
    return { EncodeModbusRegister16(static_cast<uint16_t>(value), item.m_NetworkByteOrder) };
}

inline std::vector<uint16_t> EncodeModbusRegisterFloatValue(const ModbusItem& item, float value)
{
    const auto words = EncodeModbusRegister32(std::bit_cast<uint32_t>(value), item.m_NetworkByteOrder);
    return { words.begin(), words.end() };
}

inline std::vector<uint16_t> EncodeModbusRegisterDoubleValue(const ModbusItem& item, double value)
{
    const auto words = EncodeModbusRegister64(std::bit_cast<uint64_t>(value), item.m_NetworkByteOrder);
    return { words.begin(), words.end() };
}
