#include "support/CanBusSimulator.hpp"

#include "support/ModbusSlaveSimulator.hpp"  /* SimulatorCrc16 - the STM32 framing uses the same CRC */

#include <algorithm>

namespace e2e
{
namespace
{
constexpr std::uint32_t STM32_HOST_TO_DEVICE_MAGIC = 0xAABBCCDD;
constexpr std::uint32_t STM32_DEVICE_TO_HOST_MAGIC = 0xAABBCCDE;
constexpr std::size_t STM32_WIRE_SIZE = 19;
constexpr std::size_t LAWICEL_MAX_LINE = 64;

void WriteU32Le(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    for(unsigned index = 0; index < 4; ++index)
        out.push_back(static_cast<std::uint8_t>(value >> (index * 8)));
}

std::uint32_t ReadU32Le(const std::uint8_t* bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8) |
        (static_cast<std::uint32_t>(bytes[2]) << 16) |
        (static_cast<std::uint32_t>(bytes[3]) << 24);
}

int HexValue(char character)
{
    if(character >= '0' && character <= '9') return character - '0';
    if(character >= 'a' && character <= 'f') return character - 'a' + 10;
    if(character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

std::optional<SimulatedCanFrame> ParseLawicelLine(std::string_view line)
{
    if(line.empty() || (line[0] != 't' && line[0] != 'T'))
        return std::nullopt;

    const std::size_t id_width = line[0] == 't' ? 3 : 8;
    if(line.size() < 1 + id_width + 1)
        return std::nullopt;

    std::uint32_t id = 0;
    for(std::size_t index = 0; index < id_width; ++index)
    {
        const int digit = HexValue(line[1 + index]);
        if(digit < 0)
            return std::nullopt;
        id = (id << 4) | static_cast<std::uint32_t>(digit);
    }

    const char length_character = line[1 + id_width];
    if(length_character < '0' || length_character > '8')
        return std::nullopt;
    const std::size_t length = static_cast<std::size_t>(length_character - '0');
    if(line.size() != 1 + id_width + 1 + length * 2)
        return std::nullopt;

    SimulatedCanFrame frame{ id, {} };
    for(std::size_t index = 0; index < length; ++index)
    {
        const int high = HexValue(line[1 + id_width + 1 + index * 2]);
        const int low = HexValue(line[1 + id_width + 2 + index * 2]);
        if(high < 0 || low < 0)
            return std::nullopt;
        frame.data.push_back(static_cast<std::uint8_t>((high << 4) | low));
    }
    return frame;
}
}

CanBusSimulator::CanBusSimulator(CanWire wire) : m_wire(wire)
{
}

void CanBusSimulator::AddNode(ICanBusNode& node)
{
    m_nodes.push_back(&node);
}

void CanBusSimulator::InjectFrame(std::uint32_t id, std::span<const std::uint8_t> data)
{
    auto encoded = EncodeForHost(id, data);
    std::scoped_lock lock(m_mutex);
    m_pendingInjections.push_back(std::move(encoded));
}

void CanBusSimulator::InjectRawBytes(std::span<const std::uint8_t> bytes)
{
    std::scoped_lock lock(m_mutex);
    m_pendingInjections.emplace_back(bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> CanBusSimulator::EncodeFrameForHost(std::uint32_t id,
    std::span<const std::uint8_t> data) const
{
    return EncodeForHost(id, data);
}

std::vector<SimulatedCanFrame> CanBusSimulator::ReceivedFrames() const
{
    std::scoped_lock lock(m_mutex);
    return m_receivedFrames;
}

std::size_t CanBusSimulator::ReceivedFrameCount() const
{
    std::scoped_lock lock(m_mutex);
    return m_receivedFrames.size();
}

std::vector<SimulatedCanFrame> CanBusSimulator::SentFrames() const
{
    std::scoped_lock lock(m_mutex);
    return m_sentFrames;
}

std::string CanBusSimulator::RawHostBytes() const
{
    std::scoped_lock lock(m_mutex);
    return m_rawHostBytes;
}

bool CanBusSimulator::SawLawicelChannelOpen() const
{
    std::scoped_lock lock(m_mutex);
    return m_sawChannelOpen;
}

void CanBusSimulator::OnDisconnected()
{
    std::scoped_lock lock(m_mutex);
    m_buffer.clear();
}

std::vector<std::uint8_t> CanBusSimulator::EncodeForHost(std::uint32_t id, std::span<const std::uint8_t> data) const
{
    std::vector<std::uint8_t> encoded;
    if(m_wire == CanWire::Stm32)
    {
        WriteU32Le(encoded, STM32_DEVICE_TO_HOST_MAGIC);
        WriteU32Le(encoded, id);
        encoded.push_back(static_cast<std::uint8_t>(data.size()));
        encoded.insert(encoded.end(), data.begin(), data.end());
        encoded.resize(STM32_WIRE_SIZE - 2, 0);
        const std::uint16_t crc = SimulatorCrc16(encoded);
        encoded.push_back(static_cast<std::uint8_t>(crc & 0xFF));
        encoded.push_back(static_cast<std::uint8_t>(crc >> 8));
        return encoded;
    }

    constexpr char digits[] = "0123456789ABCDEF";
    const bool extended = id > 0x7FF;
    std::string line;
    line.push_back(extended ? 'T' : 't');
    const std::size_t id_width = extended ? 8 : 3;
    for(std::size_t index = id_width; index > 0; --index)
        line.push_back(digits[(id >> ((index - 1) * 4)) & 0xF]);
    line.push_back(static_cast<char>('0' + data.size()));
    for(const auto byte : data)
    {
        line.push_back(digits[byte >> 4]);
        line.push_back(digits[byte & 0x0F]);
    }
    line.push_back('\r');
    encoded.assign(line.begin(), line.end());
    return encoded;
}

std::vector<SimulatedCanFrame> CanBusSimulator::DecodeStm32Stream()
{
    std::vector<SimulatedCanFrame> frames;
    std::size_t cursor = 0;
    while(m_buffer.size() - cursor >= 4)
    {
        if(ReadU32Le(m_buffer.data() + cursor) != STM32_HOST_TO_DEVICE_MAGIC)
        {
            ++cursor;
            continue;
        }
        if(m_buffer.size() - cursor < STM32_WIRE_SIZE)
            break;

        const std::uint8_t* start = m_buffer.data() + cursor;
        const std::uint8_t length = start[8];
        const std::uint16_t frame_crc = static_cast<std::uint16_t>(start[17]) |
            static_cast<std::uint16_t>(start[18] << 8);
        if(length > 8 || SimulatorCrc16(std::span<const std::uint8_t>(start, 17)) != frame_crc)
        {
            ++cursor;
            continue;
        }

        frames.push_back(SimulatedCanFrame{ ReadU32Le(start + 4), { start + 9, start + 9 + length } });
        cursor += STM32_WIRE_SIZE;
    }

    if(cursor != 0)
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(cursor));
    return frames;
}

std::vector<SimulatedCanFrame> CanBusSimulator::DecodeLawicelStream()
{
    std::vector<SimulatedCanFrame> frames;
    std::string stream(m_buffer.begin(), m_buffer.end());

    std::size_t consumed = 0;
    for(;;)
    {
        const auto end = stream.find('\r', consumed);
        if(end == std::string::npos)
            break;

        const std::string_view line(stream.data() + consumed, end - consumed);
        consumed = end + 1;

        // The adapter setup sequence the Lawicel device driver sends before any
        // traffic: a bare CR, a version query, a bitrate and a channel open.
        if(line == "O")
            m_sawChannelOpen = true;
        if(line.empty() || line == "V" || line == "S6" || line == "O" || line == "C")
            continue;

        if(auto frame = ParseLawicelLine(line))
            frames.push_back(std::move(*frame));
    }

    if(consumed != 0)
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(consumed));
    else if(m_buffer.size() > LAWICEL_MAX_LINE)
        m_buffer.clear();  /* Never let unterminated noise grow without bound */

    return frames;
}

std::vector<SimulatedCanFrame> CanBusSimulator::DecodeHostStream()
{
    return m_wire == CanWire::Stm32 ? DecodeStm32Stream() : DecodeLawicelStream();
}

CanBusWriter CanBusSimulator::MakeBusWriter(const Writer& writer)
{
    return [this, &writer](std::uint32_t id, std::span<const std::uint8_t> data)
    {
        {
            std::scoped_lock lock(m_mutex);
            m_sentFrames.push_back(SimulatedCanFrame{ id, { data.begin(), data.end() } });
        }
        writer(EncodeForHost(id, data));
    };
}

void CanBusSimulator::OnBytesReceived(std::span<const std::uint8_t> bytes, const Writer& writer)
{
    std::vector<SimulatedCanFrame> frames;
    {
        std::scoped_lock lock(m_mutex);
        m_buffer.insert(m_buffer.end(), bytes.begin(), bytes.end());
        m_rawHostBytes.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        frames = DecodeHostStream();
        m_receivedFrames.insert(m_receivedFrames.end(), frames.begin(), frames.end());
    }

    // Node callbacks run outside the simulator lock: a node may answer straight
    // away, and the write path must not be serialised behind the decoder.
    const auto bus_writer = MakeBusWriter(writer);
    for(const auto& frame : frames)
    {
        for(auto* node : m_nodes)
            node->OnBusFrame(frame, bus_writer);
    }
}

void CanBusSimulator::OnIdle(const Writer& writer)
{
    const auto bus_writer = MakeBusWriter(writer);

    for(;;)
    {
        std::vector<std::uint8_t> encoded;
        {
            std::scoped_lock lock(m_mutex);
            if(m_pendingInjections.empty())
                break;
            encoded = std::move(m_pendingInjections.front());
            m_pendingInjections.pop_front();
        }
        writer(encoded);
    }

    for(auto* node : m_nodes)
        node->OnBusIdle(bus_writer);
}
}
