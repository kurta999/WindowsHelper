#pragma once

// An ECU on the simulated CAN bus, answering UDS requests over ISO-TP.
//
// The ECU runs its own ISO-TP link, so a multi frame exchange between the
// application and this simulator is a real segmented transfer: first frame,
// flow control, consecutive frames and separation time all travel over the
// loopback socket.

#include "support/CanBusSimulator.hpp"

extern "C"
{
#include <isotp/isotp.h>
}

#include <map>
#include <optional>

namespace e2e
{
// !\brief UDS service identifiers the simulator implements.
namespace uds
{
constexpr std::uint8_t SID_DIAGNOSTIC_SESSION_CONTROL = 0x10;
constexpr std::uint8_t SID_READ_DATA_BY_IDENTIFIER = 0x22;
constexpr std::uint8_t SID_WRITE_DATA_BY_IDENTIFIER = 0x2E;
constexpr std::uint8_t SID_TESTER_PRESENT = 0x3E;

constexpr std::uint8_t POSITIVE_RESPONSE_OFFSET = 0x40;
constexpr std::uint8_t NEGATIVE_RESPONSE = 0x7F;

constexpr std::uint8_t NRC_SERVICE_NOT_SUPPORTED = 0x11;
constexpr std::uint8_t NRC_CONDITIONS_NOT_CORRECT = 0x22;
constexpr std::uint8_t NRC_REQUEST_OUT_OF_RANGE = 0x31;
constexpr std::uint8_t NRC_SECURITY_ACCESS_DENIED = 0x33;
constexpr std::uint8_t NRC_RESPONSE_PENDING = 0x78;

constexpr std::uint8_t SESSION_DEFAULT = 0x01;
constexpr std::uint8_t SESSION_EXTENDED = 0x03;

// !\brief Builds a ReadDataByIdentifier request.
[[nodiscard]] std::vector<std::uint8_t> ReadDataByIdentifier(std::uint16_t did);

// !\brief Builds a WriteDataByIdentifier request.
[[nodiscard]] std::vector<std::uint8_t> WriteDataByIdentifier(std::uint16_t did, std::span<const std::uint8_t> value);

// !\brief Builds a DiagnosticSessionControl request.
[[nodiscard]] std::vector<std::uint8_t> DiagnosticSessionControl(std::uint8_t session);

// !\brief Builds a TesterPresent request.
[[nodiscard]] std::vector<std::uint8_t> TesterPresent(bool suppress_response = false);
}

class UdsEcuSimulator final : public ICanBusNode
{
public:
    UdsEcuSimulator(std::uint32_t request_id, std::uint32_t response_id);

    /* --- ECU configuration --- */

    // !\brief Makes a DID readable with this value.
    void SetDidValue(std::uint16_t did, std::vector<std::uint8_t> value);

    // !\brief Makes a DID answer with a negative response instead of a value.
    void SetDidNegativeResponse(std::uint16_t did, std::uint8_t nrc);

    // !\brief Answers a DID read with this many 0x78 "response pending" replies first.
    void SetDidPendingReplies(std::uint16_t did, unsigned count);

    // !\brief Rejects WriteDataByIdentifier for this DID with the given NRC.
    void RejectWriteWithNrc(std::uint16_t did, std::uint8_t nrc);

    // !\brief Answers a DID write with this many 0x78 "response pending" replies first.
    void SetWritePendingReplies(std::uint16_t did, unsigned count);

    // !\brief Stops answering DiagnosticSessionControl, so the tester runs into its retry budget.
    void SetSessionControlSilent(bool silent);

    // !\brief Stops answering anything at all.
    void SetSilent(bool silent);

    // !\brief Delay inserted before each response is queued.
    void SetResponseDelay(std::chrono::milliseconds delay);

    /* --- Observation --- */
    [[nodiscard]] std::vector<std::vector<std::uint8_t>> ReceivedRequests() const;
    [[nodiscard]] std::size_t ReceivedRequestCount() const;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> WrittenDid(std::uint16_t did) const;
    [[nodiscard]] std::uint8_t ActiveSession() const;

    void OnBusFrame(const SimulatedCanFrame& frame, const CanBusWriter& writer) override;
    void OnBusIdle(const CanBusWriter& writer) override;

private:
    struct ScheduledResponse
    {
        std::vector<std::uint8_t> payload;
        std::chrono::steady_clock::time_point due;
    };

    static int SendCanFrame(void* context, std::uint32_t arbitration_id, const std::uint8_t* data, std::uint8_t size);
    static std::uint32_t Milliseconds(void* context);

    // !\brief Turns one complete UDS request into the responses it should produce.
    void HandleRequest(std::span<const std::uint8_t> request);
    void Schedule(std::vector<std::uint8_t> response, std::chrono::milliseconds extra_delay = {});
    void PumpIsoTp();

    std::uint32_t m_requestId;
    std::uint32_t m_responseId;

    IsoTpLink m_link{};
    std::uint8_t m_sendBuffer[4096]{};
    std::uint8_t m_receiveBuffer[4096]{};
    std::uint8_t m_requestBuffer[4096]{};

    // Valid only for the duration of a bus callback, which is the only time the
    // ISO-TP stack is allowed to push bytes towards the host.
    const CanBusWriter* m_currentWriter = nullptr;

    mutable std::mutex m_mutex;
    std::map<std::uint16_t, std::vector<std::uint8_t>> m_didValues;
    std::map<std::uint16_t, std::uint8_t> m_didNegativeResponses;
    std::map<std::uint16_t, unsigned> m_didPendingReplies;
    std::map<std::uint16_t, std::uint8_t> m_writeRejections;
    std::map<std::uint16_t, unsigned> m_writePendingReplies;
    std::map<std::uint16_t, std::vector<std::uint8_t>> m_writtenDids;
    std::vector<std::vector<std::uint8_t>> m_receivedRequests;
    std::deque<ScheduledResponse> m_scheduledResponses;

    std::uint8_t m_session = uds::SESSION_DEFAULT;
    bool m_sessionControlSilent = false;
    bool m_silent = false;
    std::chrono::milliseconds m_responseDelay{ 0 };
};
}
