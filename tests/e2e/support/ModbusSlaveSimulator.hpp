#pragma once

// A Modbus slave device sitting at the far end of the wire.
//
// The framing, CRC and register model here are written independently of
// src/ModbusProtocol.hpp on purpose: the simulator has to be an oracle for the
// master under test, not a mirror of it.

#include "support/E2ESupport.hpp"

#include <map>
#include <optional>
#include <vector>

namespace e2e
{
enum class ModbusWire
{
    Rtu,
    Tcp
};

// !\brief Modbus exception codes used by the tests.
enum class ModbusExceptionCode : std::uint8_t
{
    IllegalFunction = 0x01,
    IllegalDataAddress = 0x02,
    IllegalDataValue = 0x03,
    SlaveDeviceFailure = 0x04,
};

class ModbusSlaveSimulator final : public IWireDevice
{
public:
    ModbusSlaveSimulator(ModbusWire wire, std::uint8_t unit_id);

    /* --- Device model --- */
    void SetCoil(std::uint16_t address, bool value);
    [[nodiscard]] bool GetCoil(std::uint16_t address) const;
    void SetDiscreteInput(std::uint16_t address, bool value);
    void SetHoldingRegister(std::uint16_t address, std::uint16_t value);
    [[nodiscard]] std::uint16_t GetHoldingRegister(std::uint16_t address) const;
    void SetInputRegister(std::uint16_t address, std::uint16_t value);

    /* --- Fault injection --- */

    // !\brief Answer the next request carrying this function code with an exception.
    void InjectException(std::uint8_t function_code, ModbusExceptionCode code);

    // !\brief Corrupt the CRC (RTU) or the MBAP length (TCP) of the next response.
    void CorruptNextResponse();

    // !\brief Stay silent for the next requests, so the master runs into its timeout.
    void DropNextResponses(unsigned count);

    // !\brief Answer with a different unit id than the one addressed.
    void AnswerWithWrongUnitId(bool enable);

    // !\brief Answer with a function code the master did not ask for.
    void AnswerWithWrongFunctionCode(bool enable);

    // !\brief Announce this byte count in the next read response, whatever the payload really is.
    void OverrideNextByteCount(std::uint8_t byte_count);

    // !\brief Delay every response by this amount.
    void SetResponseDelay(std::chrono::milliseconds delay);

    // !\brief Delay the next responses far enough that the master gives up on them first.
    void DelayNextResponses(unsigned count, std::chrono::milliseconds delay);

    // !\brief Dribble each response onto the wire in chunks of this size, as a slow link would.
    void SetResponseFragmentation(std::size_t chunk_size);

    /* --- Observation --- */
    [[nodiscard]] std::vector<std::vector<std::uint8_t>> Requests() const;
    [[nodiscard]] std::size_t RequestCount() const;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> LastRequest() const;

    void OnBytesReceived(std::span<const std::uint8_t> bytes, const Writer& writer) override;
    void OnDisconnected() override;

private:
    // !\brief Number of bytes the framing rules say the buffered request needs, 0 while unknown.
    [[nodiscard]] std::size_t ExpectedRequestSize() const;

    // !\brief Builds the protocol data unit answering one request.
    [[nodiscard]] std::vector<std::uint8_t> BuildPdu(std::span<const std::uint8_t> pdu);

    [[nodiscard]] std::vector<std::uint8_t> ReadBits(std::uint8_t function_code, std::uint16_t offset,
        std::uint16_t count, const std::map<std::uint16_t, bool>& source) const;
    [[nodiscard]] std::vector<std::uint8_t> ReadRegisters(std::uint8_t function_code, std::uint16_t offset,
        std::uint16_t count, const std::map<std::uint16_t, std::uint16_t>& source) const;
    [[nodiscard]] static std::vector<std::uint8_t> Exception(std::uint8_t function_code, ModbusExceptionCode code);

    void Respond(std::span<const std::uint8_t> request, std::span<const std::uint8_t> raw_pdu, const Writer& writer);

    ModbusWire m_wire;
    std::uint8_t m_unitId;

    mutable std::mutex m_mutex;
    std::vector<std::uint8_t> m_buffer;
    std::vector<std::vector<std::uint8_t>> m_requests;

    std::map<std::uint16_t, bool> m_coils;
    std::map<std::uint16_t, bool> m_discreteInputs;
    std::map<std::uint16_t, std::uint16_t> m_holdingRegisters;
    std::map<std::uint16_t, std::uint16_t> m_inputRegisters;

    std::map<std::uint8_t, ModbusExceptionCode> m_injectedExceptions;
    bool m_corruptNextResponse = false;
    unsigned m_dropCount = 0;
    bool m_wrongUnitId = false;
    bool m_wrongFunctionCode = false;
    std::optional<std::uint8_t> m_byteCountOverride;
    std::chrono::milliseconds m_responseDelay{ 0 };
    unsigned m_delayedResponseCount = 0;
    std::chrono::milliseconds m_delayedResponseDelay{ 0 };
    std::size_t m_fragmentSize = 0;
};

// !\brief Modbus RTU CRC-16, written out here so the simulator does not share code with the master.
[[nodiscard]] std::uint16_t SimulatorCrc16(std::span<const std::uint8_t> bytes);
}
