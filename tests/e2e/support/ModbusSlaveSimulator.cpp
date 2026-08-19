#include "support/ModbusSlaveSimulator.hpp"

#include <algorithm>

namespace e2e
{
namespace
{
constexpr std::uint8_t FC_READ_COILS = 0x01;
constexpr std::uint8_t FC_READ_DISCRETE_INPUTS = 0x02;
constexpr std::uint8_t FC_READ_HOLDING_REGISTERS = 0x03;
constexpr std::uint8_t FC_READ_INPUT_REGISTERS = 0x04;
constexpr std::uint8_t FC_WRITE_SINGLE_COIL = 0x05;
constexpr std::uint8_t FC_WRITE_SINGLE_REGISTER = 0x06;
constexpr std::uint8_t FC_WRITE_MULTIPLE_REGISTERS = 0x10;

constexpr std::size_t MBAP_SIZE = 6;
constexpr std::size_t RTU_CRC_SIZE = 2;

std::uint16_t ReadBigEndian(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
}

void AppendBigEndian(std::vector<std::uint8_t>& out, std::uint16_t value)
{
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

template <typename Map, typename Value>
Value ValueOrDefault(const Map& map, std::uint16_t key, Value fallback)
{
    const auto it = map.find(key);
    return it == map.end() ? fallback : static_cast<Value>(it->second);
}
}

std::uint16_t SimulatorCrc16(std::span<const std::uint8_t> bytes)
{
    std::uint16_t crc = 0xFFFF;
    for(const auto byte : bytes)
    {
        crc = static_cast<std::uint16_t>(crc ^ byte);
        for(int bit = 0; bit < 8; ++bit)
        {
            const bool lsb = (crc & 1) != 0;
            crc = static_cast<std::uint16_t>(crc >> 1);
            if(lsb)
                crc = static_cast<std::uint16_t>(crc ^ 0xA001);
        }
    }
    return crc;
}

ModbusSlaveSimulator::ModbusSlaveSimulator(ModbusWire wire, std::uint8_t unit_id) :
    m_wire(wire), m_unitId(unit_id)
{
}

void ModbusSlaveSimulator::SetCoil(std::uint16_t address, bool value)
{
    std::scoped_lock lock(m_mutex);
    m_coils[address] = value;
}

bool ModbusSlaveSimulator::GetCoil(std::uint16_t address) const
{
    std::scoped_lock lock(m_mutex);
    return ValueOrDefault(m_coils, address, false);
}

void ModbusSlaveSimulator::SetDiscreteInput(std::uint16_t address, bool value)
{
    std::scoped_lock lock(m_mutex);
    m_discreteInputs[address] = value;
}

void ModbusSlaveSimulator::SetHoldingRegister(std::uint16_t address, std::uint16_t value)
{
    std::scoped_lock lock(m_mutex);
    m_holdingRegisters[address] = value;
}

std::uint16_t ModbusSlaveSimulator::GetHoldingRegister(std::uint16_t address) const
{
    std::scoped_lock lock(m_mutex);
    return ValueOrDefault(m_holdingRegisters, address, std::uint16_t{ 0 });
}

void ModbusSlaveSimulator::SetInputRegister(std::uint16_t address, std::uint16_t value)
{
    std::scoped_lock lock(m_mutex);
    m_inputRegisters[address] = value;
}

void ModbusSlaveSimulator::InjectException(std::uint8_t function_code, ModbusExceptionCode code)
{
    std::scoped_lock lock(m_mutex);
    m_injectedExceptions[function_code] = code;
}

void ModbusSlaveSimulator::CorruptNextResponse()
{
    std::scoped_lock lock(m_mutex);
    m_corruptNextResponse = true;
}

void ModbusSlaveSimulator::DropNextResponses(unsigned count)
{
    std::scoped_lock lock(m_mutex);
    m_dropCount = count;
}

void ModbusSlaveSimulator::AnswerWithWrongUnitId(bool enable)
{
    std::scoped_lock lock(m_mutex);
    m_wrongUnitId = enable;
}

void ModbusSlaveSimulator::AnswerWithWrongFunctionCode(bool enable)
{
    std::scoped_lock lock(m_mutex);
    m_wrongFunctionCode = enable;
}

void ModbusSlaveSimulator::OverrideNextByteCount(std::uint8_t byte_count)
{
    std::scoped_lock lock(m_mutex);
    m_byteCountOverride = byte_count;
}

void ModbusSlaveSimulator::SetResponseDelay(std::chrono::milliseconds delay)
{
    std::scoped_lock lock(m_mutex);
    m_responseDelay = delay;
}

void ModbusSlaveSimulator::DelayNextResponses(unsigned count, std::chrono::milliseconds delay)
{
    std::scoped_lock lock(m_mutex);
    m_delayedResponseCount = count;
    m_delayedResponseDelay = delay;
}

void ModbusSlaveSimulator::SetResponseFragmentation(std::size_t chunk_size)
{
    std::scoped_lock lock(m_mutex);
    m_fragmentSize = chunk_size;
}

std::vector<std::vector<std::uint8_t>> ModbusSlaveSimulator::Requests() const
{
    std::scoped_lock lock(m_mutex);
    return m_requests;
}

std::size_t ModbusSlaveSimulator::RequestCount() const
{
    std::scoped_lock lock(m_mutex);
    return m_requests.size();
}

std::optional<std::vector<std::uint8_t>> ModbusSlaveSimulator::LastRequest() const
{
    std::scoped_lock lock(m_mutex);
    if(m_requests.empty())
        return std::nullopt;
    return m_requests.back();
}

void ModbusSlaveSimulator::OnDisconnected()
{
    std::scoped_lock lock(m_mutex);
    m_buffer.clear();
}

std::size_t ModbusSlaveSimulator::ExpectedRequestSize() const
{
    if(m_wire == ModbusWire::Tcp)
    {
        if(m_buffer.size() < MBAP_SIZE)
            return 0;
        return MBAP_SIZE + ReadBigEndian(m_buffer, 4);
    }

    if(m_buffer.size() < 2)
        return 0;

    switch(m_buffer[1])
    {
        case FC_READ_COILS:
        case FC_READ_DISCRETE_INPUTS:
        case FC_READ_HOLDING_REGISTERS:
        case FC_READ_INPUT_REGISTERS:
        case FC_WRITE_SINGLE_COIL:
        case FC_WRITE_SINGLE_REGISTER:
            return 8;
        case FC_WRITE_MULTIPLE_REGISTERS:
            return m_buffer.size() < 7 ? 0 : 9u + m_buffer[6];
        default:
            // A function code the simulator does not model. The custom command
            // tests send a fixed eight byte frame.
            return 8;
    }
}

std::vector<std::uint8_t> ModbusSlaveSimulator::Exception(std::uint8_t function_code, ModbusExceptionCode code)
{
    return { static_cast<std::uint8_t>(function_code | 0x80), static_cast<std::uint8_t>(code) };
}

std::vector<std::uint8_t> ModbusSlaveSimulator::ReadBits(std::uint8_t function_code, std::uint16_t offset,
    std::uint16_t count, const std::map<std::uint16_t, bool>& source) const
{
    if(count == 0 || count > 2000)
        return Exception(function_code, ModbusExceptionCode::IllegalDataValue);

    const std::size_t byte_count = (static_cast<std::size_t>(count) + 7) / 8;
    std::vector<std::uint8_t> pdu{ function_code, static_cast<std::uint8_t>(byte_count) };
    pdu.resize(2 + byte_count, 0);
    for(std::uint16_t index = 0; index < count; ++index)
    {
        if(ValueOrDefault(source, static_cast<std::uint16_t>(offset + index), false))
            pdu[2 + index / 8] |= static_cast<std::uint8_t>(1u << (index % 8));
    }
    return pdu;
}

std::vector<std::uint8_t> ModbusSlaveSimulator::ReadRegisters(std::uint8_t function_code, std::uint16_t offset,
    std::uint16_t count, const std::map<std::uint16_t, std::uint16_t>& source) const
{
    if(count == 0 || count > 125)
        return Exception(function_code, ModbusExceptionCode::IllegalDataValue);

    std::vector<std::uint8_t> pdu{ function_code, static_cast<std::uint8_t>(count * 2) };
    for(std::uint16_t index = 0; index < count; ++index)
        AppendBigEndian(pdu, ValueOrDefault(source, static_cast<std::uint16_t>(offset + index), std::uint16_t{ 0 }));
    return pdu;
}

std::vector<std::uint8_t> ModbusSlaveSimulator::BuildPdu(std::span<const std::uint8_t> pdu)
{
    const std::uint8_t function_code = pdu[0];

    const auto injected = m_injectedExceptions.find(function_code);
    if(injected != m_injectedExceptions.end())
    {
        const auto code = injected->second;
        m_injectedExceptions.erase(injected);
        return Exception(function_code, code);
    }

    if(pdu.size() < 5)
        return Exception(function_code, ModbusExceptionCode::IllegalDataValue);

    const std::uint16_t offset = ReadBigEndian(pdu, 1);
    const std::uint16_t argument = ReadBigEndian(pdu, 3);

    switch(function_code)
    {
        case FC_READ_COILS:
            return ReadBits(function_code, offset, argument, m_coils);
        case FC_READ_DISCRETE_INPUTS:
            return ReadBits(function_code, offset, argument, m_discreteInputs);
        case FC_READ_HOLDING_REGISTERS:
            return ReadRegisters(function_code, offset, argument, m_holdingRegisters);
        case FC_READ_INPUT_REGISTERS:
            return ReadRegisters(function_code, offset, argument, m_inputRegisters);
        case FC_WRITE_SINGLE_COIL:
        {
            if(argument != 0x0000 && argument != 0xFF00)
                return Exception(function_code, ModbusExceptionCode::IllegalDataValue);
            m_coils[offset] = argument == 0xFF00;
            return { pdu.begin(), pdu.end() };  /* A write is acknowledged by echoing the request */
        }
        case FC_WRITE_SINGLE_REGISTER:
        {
            m_holdingRegisters[offset] = argument;
            return { pdu.begin(), pdu.end() };
        }
        case FC_WRITE_MULTIPLE_REGISTERS:
        {
            if(pdu.size() < 6 || argument == 0 || argument > 123)
                return Exception(function_code, ModbusExceptionCode::IllegalDataValue);
            const std::uint8_t byte_count = pdu[5];
            if(byte_count != argument * 2 || pdu.size() < 6u + byte_count)
                return Exception(function_code, ModbusExceptionCode::IllegalDataValue);
            for(std::uint16_t index = 0; index < argument; ++index)
                m_holdingRegisters[static_cast<std::uint16_t>(offset + index)] = ReadBigEndian(pdu, 6 + index * 2u);
            return { function_code, pdu[1], pdu[2], pdu[3], pdu[4] };
        }
        default:
            return Exception(function_code, ModbusExceptionCode::IllegalFunction);
    }
}

void ModbusSlaveSimulator::Respond(std::span<const std::uint8_t> request, std::span<const std::uint8_t> raw_pdu,
    const Writer& writer)
{
    const std::uint8_t unit_id = m_wrongUnitId ? static_cast<std::uint8_t>(m_unitId + 1) : m_unitId;

    std::vector<std::uint8_t> pdu(raw_pdu.begin(), raw_pdu.end());
    if(m_wrongFunctionCode && !pdu.empty())
        pdu[0] = static_cast<std::uint8_t>(pdu[0] == 0x03 ? 0x04 : 0x03);
    if(m_byteCountOverride.has_value() && pdu.size() >= 2)
    {
        pdu[1] = *m_byteCountOverride;  /* The announced length no longer matches the payload */
        m_byteCountOverride.reset();
    }

    std::vector<std::uint8_t> response;
    if(m_wire == ModbusWire::Tcp)
    {
        const std::uint16_t transaction_id = ReadBigEndian(request, 0);
        std::uint16_t length = static_cast<std::uint16_t>(pdu.size() + 1);
        if(m_corruptNextResponse)
        {
            m_corruptNextResponse = false;
            length = static_cast<std::uint16_t>(length + 3);  /* MBAP length no longer describes the payload */
        }
        AppendBigEndian(response, transaction_id);
        AppendBigEndian(response, 0);
        AppendBigEndian(response, length);
        response.push_back(unit_id);
        response.insert(response.end(), pdu.begin(), pdu.end());
    }
    else
    {
        response.push_back(unit_id);
        response.insert(response.end(), pdu.begin(), pdu.end());
        std::uint16_t crc = SimulatorCrc16(response);
        if(m_corruptNextResponse)
        {
            m_corruptNextResponse = false;
            crc = static_cast<std::uint16_t>(crc ^ 0xFFFF);
        }
        response.push_back(static_cast<std::uint8_t>(crc & 0xFF));
        response.push_back(static_cast<std::uint8_t>(crc >> 8));
    }

    auto delay = m_responseDelay;
    if(m_delayedResponseCount > 0)
    {
        --m_delayedResponseCount;
        delay += m_delayedResponseDelay;
    }
    if(delay.count() > 0)
        std::this_thread::sleep_for(delay);

    if(m_fragmentSize == 0)
    {
        writer(response);
        return;
    }

    // A slow or busy link delivers one response as several reads. The master
    // has to hold the pieces until the frame is complete.
    for(std::size_t offset = 0; offset < response.size(); offset += m_fragmentSize)
    {
        const std::size_t chunk = std::min(m_fragmentSize, response.size() - offset);
        writer(std::span<const std::uint8_t>(response.data() + offset, chunk));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void ModbusSlaveSimulator::OnBytesReceived(std::span<const std::uint8_t> bytes, const Writer& writer)
{
    std::scoped_lock lock(m_mutex);
    m_buffer.insert(m_buffer.end(), bytes.begin(), bytes.end());

    for(;;)
    {
        const std::size_t expected = ExpectedRequestSize();
        if(expected == 0 || m_buffer.size() < expected)
            return;

        std::vector<std::uint8_t> request(m_buffer.begin(), m_buffer.begin() + expected);
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(expected));
        m_requests.push_back(request);

        if(m_dropCount > 0)
        {
            --m_dropCount;
            continue;
        }

        std::span<const std::uint8_t> pdu;
        if(m_wire == ModbusWire::Tcp)
        {
            if(request.size() < MBAP_SIZE + 2 || request[MBAP_SIZE] != m_unitId)
                continue;
            pdu = std::span<const std::uint8_t>(request).subspan(MBAP_SIZE + 1);
        }
        else
        {
            if(request.size() < 2 + RTU_CRC_SIZE)
                continue;
            const auto body = std::span<const std::uint8_t>(request).first(request.size() - RTU_CRC_SIZE);
            const std::uint16_t received_crc = static_cast<std::uint16_t>(
                request[request.size() - 2] | (request[request.size() - 1] << 8));
            if(SimulatorCrc16(body) != received_crc)
                continue;  /* A real slave stays silent when the CRC does not match */
            if(request[0] != m_unitId)
                continue;
            pdu = body.subspan(1);
        }

        if(pdu.empty())
            continue;

        const auto response_pdu = BuildPdu(pdu);
        Respond(request, response_pdu, writer);
    }
}
}
