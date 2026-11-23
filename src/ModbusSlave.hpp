#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <span>
#include <vector>

namespace modbus
{
enum class SlaveTable : std::uint8_t { Coil, DiscreteInput, HoldingRegister, InputRegister };

struct SlaveRegister
{
    std::uint8_t unit;
    SlaveTable table;
    std::uint16_t address;
    std::uint16_t value;
    bool operator==(const SlaveRegister&) const = default;
};

struct SlaveRequest
{
    bool serial;
    std::uint8_t unit;
    std::uint8_t function;
    std::uint8_t exception;
    bool operator==(const SlaveRequest&) const = default;
};

class Slave
{
public:
    void Set(std::span<const SlaveRegister> entries);
    void Replace(std::span<const SlaveRegister> entries);
    void Remove(std::uint8_t unit, SlaveTable table, std::uint16_t address);
    [[nodiscard]] std::vector<SlaveRegister> Registers() const;
    [[nodiscard]] std::vector<SlaveRegister> Registers(std::uint8_t unit, SlaveTable table,
        std::uint16_t first, unsigned limit) const;
    [[nodiscard]] std::vector<SlaveRequest> Requests() const;
    [[nodiscard]] std::vector<std::uint8_t> ReplyTcp(std::span<const std::uint8_t> frame);
    [[nodiscard]] std::vector<std::uint8_t> ReplyRtu(std::span<const std::uint8_t> frame);

private:
    using RegistersByAddress = std::map<std::uint16_t, std::uint16_t>;
    using Unit = std::array<RegistersByAddress, 4>;
    using Units = std::map<std::uint8_t, Unit>;

    static std::vector<std::uint8_t> Execute(Unit& unit, std::span<const std::uint8_t> pdu);
    static void Insert(Units& units, const SlaveRegister& entry);
    void Record(bool serial, std::uint8_t unit, std::span<const std::uint8_t> response);

    mutable std::mutex m_mutex;
    Units m_units;
    std::deque<SlaveRequest> m_requests;
};

// A complete MBAP prefix yields the total ADU size. Zero indicates an invalid header.
[[nodiscard]] std::size_t TcpSlaveFrameSize(std::span<const std::uint8_t> header);
inline constexpr std::size_t MaxRtuSlaveFrameSize = 256;
}
