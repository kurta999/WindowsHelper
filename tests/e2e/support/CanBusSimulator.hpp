#pragma once

// A CAN adapter and the bus behind it, sitting at the far end of the wire.
//
// The adapter understands both wire protocols the application speaks: the
// STM32 binary framing and the Lawicel ASCII framing. Both codecs are
// implemented here rather than reused from src/CanCodecs.hpp so the simulator
// can act as an oracle for the production encoder and decoder.

#include "support/E2ESupport.hpp"

#include <deque>
#include <string>

namespace e2e
{
enum class CanWire
{
    Stm32,
    Lawicel
};

struct SimulatedCanFrame
{
    std::uint32_t id{};
    std::vector<std::uint8_t> data;

    bool operator==(const SimulatedCanFrame&) const = default;
};

// !\brief Sends a frame from the simulated bus back to the host under test.
using CanBusWriter = std::function<void(std::uint32_t id, std::span<const std::uint8_t> data)>;

// !\brief A device listening on the simulated CAN bus.
class ICanBusNode
{
public:
    virtual ~ICanBusNode() = default;

    // !\brief A frame the host put on the bus.
    virtual void OnBusFrame(const SimulatedCanFrame& frame, const CanBusWriter& writer) = 0;

    // !\brief Called continuously so nodes can run their own timers.
    virtual void OnBusIdle(const CanBusWriter&) {}
};

class CanBusSimulator final : public IWireDevice
{
public:
    explicit CanBusSimulator(CanWire wire);

    // !\brief Attaches a device to the simulated bus. Not thread safe; call before the host connects.
    void AddNode(ICanBusNode& node);

    // !\brief Queues a frame to be pushed to the host on the next idle pass.
    void InjectFrame(std::uint32_t id, std::span<const std::uint8_t> data);

    // !\brief Queues raw bytes, so tests can put malformed traffic on the wire.
    void InjectRawBytes(std::span<const std::uint8_t> bytes);

    // !\brief The wire bytes a device-to-host frame consists of, for tests that
    // want to deliver one in pieces.
    [[nodiscard]] std::vector<std::uint8_t> EncodeFrameForHost(std::uint32_t id,
        std::span<const std::uint8_t> data) const;

    // !\brief Frames the host has put on the bus, in order.
    [[nodiscard]] std::vector<SimulatedCanFrame> ReceivedFrames() const;
    [[nodiscard]] std::size_t ReceivedFrameCount() const;

    // !\brief Frames the simulated devices have put on the bus, in order.
    [[nodiscard]] std::vector<SimulatedCanFrame> SentFrames() const;

    // !\brief Raw bytes the host wrote, including any Lawicel setup commands.
    [[nodiscard]] std::string RawHostBytes() const;

    // !\brief Whether the Lawicel setup handshake was seen (CR, V, S6, O).
    [[nodiscard]] bool SawLawicelChannelOpen() const;

    void OnBytesReceived(std::span<const std::uint8_t> bytes, const Writer& writer) override;
    void OnIdle(const Writer& writer) override;
    void OnDisconnected() override;

private:
    // !\brief Decodes whatever complete frames the host stream currently holds.
    [[nodiscard]] std::vector<SimulatedCanFrame> DecodeHostStream();
    [[nodiscard]] std::vector<SimulatedCanFrame> DecodeStm32Stream();
    [[nodiscard]] std::vector<SimulatedCanFrame> DecodeLawicelStream();

    // !\brief Encodes a bus frame in the direction of the host.
    [[nodiscard]] std::vector<std::uint8_t> EncodeForHost(std::uint32_t id, std::span<const std::uint8_t> data) const;

    [[nodiscard]] CanBusWriter MakeBusWriter(const Writer& writer);

    CanWire m_wire;
    std::vector<ICanBusNode*> m_nodes;

    mutable std::mutex m_mutex;
    std::vector<std::uint8_t> m_buffer;
    std::string m_rawHostBytes;
    std::vector<SimulatedCanFrame> m_receivedFrames;
    std::vector<SimulatedCanFrame> m_sentFrames;
    std::deque<std::vector<std::uint8_t>> m_pendingInjections;
    bool m_sawChannelOpen = false;
};

// !\brief A node that echoes every frame back with a fixed id offset.
class EchoCanNode final : public ICanBusNode
{
public:
    explicit EchoCanNode(std::uint32_t id_offset = 0x100) : m_idOffset(id_offset) {}

    void SetIdOffset(std::uint32_t id_offset) { m_idOffset = id_offset; }

    void OnBusFrame(const SimulatedCanFrame& frame, const CanBusWriter& writer) override
    {
        writer(frame.id + m_idOffset, frame.data);
    }

private:
    std::uint32_t m_idOffset;
};
}
