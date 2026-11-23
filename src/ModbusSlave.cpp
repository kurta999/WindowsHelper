#include "ModbusSlave.hpp"
#include "ModbusProtocol.hpp"

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace modbus
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

constexpr std::uint8_t IllegalFunction = 1;
constexpr std::uint8_t IllegalAddress = 2;
constexpr std::uint8_t IllegalValue = 3;
constexpr std::uint8_t UnitUnavailable = 11;
constexpr std::size_t RequestLogSize = 300;

std::uint16_t Word(View bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
}

Bytes Exception(std::uint8_t function, std::uint8_t code)
{
    return {static_cast<std::uint8_t>(function | 0x80), code};
}

bool IsBitTable(SlaveTable table)
{
    return table == SlaveTable::Coil || table == SlaveTable::DiscreteInput;
}

void Validate(const SlaveRegister& entry)
{
    if(static_cast<unsigned>(entry.table) >= 4 || (IsBitTable(entry.table) && entry.value > 1))
        throw std::invalid_argument("Invalid Modbus table or bit value.");
}

template<typename Table>
bool Contains(const Table& table, std::uint16_t start, std::uint16_t count)
{
    if(static_cast<unsigned>(start) + count > 65536)
        return false;
    auto it = table.lower_bound(start);
    for(unsigned address = start; address < static_cast<unsigned>(start) + count; ++address, ++it)
    {
        if(it == table.end() || it->first != address)
            return false;
    }
    return true;
}

template<typename Table>
Bytes ReadValues(const Table& table, std::uint8_t function, std::uint16_t start, std::uint16_t count,
    bool bits)
{
    const auto byte_count = bits ? (count + 7) / 8 : 2 * count;
    Bytes result{function, static_cast<std::uint8_t>(byte_count)};
    result.reserve(2 + byte_count);
    if(bits)
        result.resize(2 + byte_count);
    auto it = table.lower_bound(start);
    for(std::uint16_t i = 0; i < count; ++i, ++it)
    {
        const auto value = it->second;
        if(bits)
            result[2 + i / 8] |= static_cast<std::uint8_t>(value << (i % 8));
        else
            AppendUint16(result, value);
    }
    return result;
}

Bytes DeviceIdentification(View pdu)
{
    constexpr std::uint8_t function = 0x2b;
    if(pdu.size() < 2)
        return Exception(function, IllegalValue);
    if(pdu[1] != 0x0e)
        return Exception(function, IllegalFunction);
    if(pdu.size() != 4 || pdu[2] < 1 || pdu[2] > 4)
        return Exception(function, IllegalValue);

    constexpr std::array<std::string_view, 3> objects{"WindowsHelper", "ProtocolServers", "1"};
    const bool individual = pdu[2] == 4;
    if(individual && pdu[3] >= objects.size())
        return Exception(function, IllegalAddress);
    const std::size_t first = pdu[3] < objects.size() ? pdu[3] : 0;
    const std::size_t end = individual ? first + 1 : objects.size();
    Bytes response{function, 0x0e, pdu[2], 0x81, 0, 0, static_cast<std::uint8_t>(end - first)};
    for(std::size_t i = first; i < end; ++i)
    {
        response.push_back(static_cast<std::uint8_t>(i));
        response.push_back(static_cast<std::uint8_t>(objects[i].size()));
        response.insert(response.end(), objects[i].begin(), objects[i].end());
    }
    return response;
}

bool BroadcastWrite(std::uint8_t function)
{
    return function == 5 || function == 6 || function == 15 || function == 16 || function == 22;
}
}

void Slave::Insert(Units& units, const SlaveRegister& entry)
{
    units[entry.unit][static_cast<std::size_t>(entry.table)][entry.address] = entry.value;
}

void Slave::Set(std::span<const SlaveRegister> entries)
{
    for(const auto& entry : entries)
        Validate(entry);
    const std::scoped_lock lock(m_mutex);
    for(const auto& entry : entries)
        Insert(m_units, entry);
}

void Slave::Replace(std::span<const SlaveRegister> entries)
{
    Units units;
    for(const auto& entry : entries)
    {
        Validate(entry);
        Insert(units, entry);
    }
    const std::scoped_lock lock(m_mutex);
    m_units.swap(units);
}

void Slave::Remove(std::uint8_t unit, SlaveTable table, std::uint16_t address)
{
    Validate({unit, table, address, 0});
    const std::scoped_lock lock(m_mutex);
    const auto it = m_units.find(unit);
    if(it == m_units.end())
        return;
    it->second[static_cast<std::size_t>(table)].erase(address);
    if(std::ranges::all_of(it->second, [](const auto& values) { return values.empty(); }))
        m_units.erase(it);
}

std::vector<SlaveRegister> Slave::Registers() const
{
    const std::scoped_lock lock(m_mutex);
    std::vector<SlaveRegister> result;
    for(const auto& [id, unit] : m_units)
        for(std::size_t index = 0; index < unit.size(); ++index)
            for(const auto& [address, value] : unit[index])
                result.push_back({id, static_cast<SlaveTable>(index), address, value});
    return result;
}

std::vector<SlaveRequest> Slave::Requests() const
{
    const std::scoped_lock lock(m_mutex);
    return {m_requests.begin(), m_requests.end()};
}

std::vector<SlaveRegister> Slave::Registers(std::uint8_t unit, SlaveTable table, std::uint16_t first, unsigned limit) const
{
    Validate({unit, table, first, 0});
    const std::scoped_lock lock(m_mutex);
    const auto it = m_units.find(unit);
    if(it == m_units.end())
        return {};
    const auto& values = it->second[static_cast<std::size_t>(table)];
    std::vector<SlaveRegister> result;
    for(auto value = values.lower_bound(first); value != values.end() && limit > 0; ++value, --limit)
        result.push_back({unit, table, value->first, value->second});
    return result;
}

void Slave::Record(bool serial, std::uint8_t unit, View response)
{
    const auto function = static_cast<std::uint8_t>(response[0] & 0x7f);
    const auto exception = (response[0] & 0x80) != 0 ? response[1] : std::uint8_t{0};
    if(m_requests.size() == RequestLogSize)
        m_requests.pop_front();
    m_requests.push_back({serial, unit, function, exception});
}

Bytes Slave::Execute(Unit& unit, View pdu)
{
    const auto function = pdu[0];
    if(function == 0x2b)
        return DeviceIdentification(pdu);

    if(function >= FC_ReadCoilStatus && function <= FC_ReadInputRegister)
    {
        if(pdu.size() != 5)
            return Exception(function, IllegalValue);
        const auto start = Word(pdu, 1);
        const auto count = Word(pdu, 3);
        const bool bits = function <= FC_ReadInputStatus;
        if(count == 0 || count > (bits ? 2000 : 125))
            return Exception(function, IllegalValue);
        const auto& table = unit[function - 1];
        if(!Contains(table, start, count))
            return Exception(function, IllegalAddress);
        return ReadValues(table, function, start, count, bits);
    }

    if(function == FC_ForceSingleCoil || function == FC_WriteSingleRegister || function == 22)
    {
        if(pdu.size() != (function == 22 ? 7 : 5))
            return Exception(function, IllegalValue);
        const bool coil = function == FC_ForceSingleCoil;
        const auto start = Word(pdu, 1);
        const auto value = Word(pdu, 3);
        if(coil && value != 0 && value != 0xff00)
            return Exception(function, IllegalValue);
        auto& table = unit[coil ? 0 : 2];
        if(!Contains(table, start, 1))
            return Exception(function, IllegalAddress);
        auto& current = table.at(start);
        if(function == 22)
            current = static_cast<std::uint16_t>((current & value) | (Word(pdu, 5) & ~value));
        else
            current = coil ? static_cast<std::uint16_t>(value != 0) : value;
        return {pdu.begin(), pdu.end()};
    }

    if(function == 15 || function == FC_WriteMultipleRegister || function == 23)
    {
        const bool coils = function == 15;
        const bool read_write = function == 23;
        const std::size_t offset = read_write ? 5 : 1;
        const std::size_t data = offset + 5;
        if(pdu.size() < data)
            return Exception(function, IllegalValue);
        const auto start = Word(pdu, offset);
        const auto count = Word(pdu, offset + 2);
        const auto byte_count = static_cast<std::size_t>(coils ? (count + 7) / 8 : 2 * count);
        const auto read_start = read_write ? Word(pdu, 1) : std::uint16_t{0};
        const auto read_count = read_write ? Word(pdu, 3) : std::uint16_t{0};
        const auto max_count = coils ? 1968 : (read_write ? 121 : 123);
        if(count == 0 || count > max_count || pdu[data - 1] != byte_count ||
            pdu.size() != data + byte_count || (read_write && (read_count == 0 || read_count > 125)))
            return Exception(function, IllegalValue);
        auto& table = unit[coils ? 0 : 2];
        if(!Contains(table, start, count) || (read_write && !Contains(table, read_start, read_count)))
            return Exception(function, IllegalAddress);
        for(std::uint16_t i = 0; i < count; ++i)
        {
            table.at(static_cast<std::uint16_t>(start + i)) = coils
                ? static_cast<std::uint16_t>((pdu[data + i / 8] >> (i % 8)) & 1)
                : Word(pdu, data + 2 * i);
        }
        if(read_write)
            return ReadValues(table, function, read_start, read_count, false);
        return {pdu.begin(), pdu.begin() + 5};
    }
    return Exception(function, IllegalFunction);
}

std::size_t TcpSlaveFrameSize(View header)
{
    if(header.size() < kMbapHeaderSize || Word(header, 2) != 0)
        return 0;
    const auto length = Word(header, 4);
    return length >= 2 && length <= 254 ? kMbapHeaderSize + length : 0;
}

Bytes Slave::ReplyTcp(View frame)
{
    if(frame.empty() || TcpSlaveFrameSize(frame) != frame.size())
        return {};
    const auto unit = frame[6];
    const auto pdu = frame.subspan(7);
    if((pdu[0] & 0x80) != 0)
        return {};
    const std::scoped_lock lock(m_mutex);
    const auto it = m_units.find(unit);
    const auto response = it == m_units.end() ? Exception(pdu[0], UnitUnavailable) : Execute(it->second, pdu);
    Record(false, unit, response);
    Bytes reply{frame[0], frame[1], 0, 0};
    AppendUint16(reply, static_cast<std::uint16_t>(response.size() + 1));
    reply.push_back(unit);
    reply.insert(reply.end(), response.begin(), response.end());
    return reply;
}

Bytes Slave::ReplyRtu(View frame)
{
    if(frame.size() < 4 || frame.size() > MaxRtuSlaveFrameSize || frame[0] > 247 || (frame[1] & 0x80) != 0)
        return {};
    const auto crc = utils::Crc16Modbus(frame.first(frame.size() - 2));
    if(frame[frame.size() - 2] != (crc & 0xff) || frame.back() != (crc >> 8))
        return {};
    const auto id = frame[0];
    const auto pdu = frame.subspan(1, frame.size() - 3);
    const std::scoped_lock lock(m_mutex);
    if(id == 0)
    {
        if(BroadcastWrite(pdu[0]))
        {
            for(auto& [unit_id, unit] : m_units)
                if(unit_id > 0 && unit_id <= 247)
                    Record(true, 0, Execute(unit, pdu));
        }
        return {};
    }
    const auto it = m_units.find(id);
    if(it == m_units.end())
        return {};
    const auto response = Execute(it->second, pdu);
    Record(true, id, response);
    Bytes reply{id};
    reply.insert(reply.end(), response.begin(), response.end());
    AppendCrc(reply);
    return reply;
}
}
