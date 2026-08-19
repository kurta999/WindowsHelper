#include "support/UdsEcuSimulator.hpp"

#include <algorithm>

namespace e2e
{
namespace uds
{
std::vector<std::uint8_t> ReadDataByIdentifier(std::uint16_t did)
{
    return { SID_READ_DATA_BY_IDENTIFIER,
        static_cast<std::uint8_t>(did >> 8), static_cast<std::uint8_t>(did & 0xFF) };
}

std::vector<std::uint8_t> WriteDataByIdentifier(std::uint16_t did, std::span<const std::uint8_t> value)
{
    std::vector<std::uint8_t> request{ SID_WRITE_DATA_BY_IDENTIFIER,
        static_cast<std::uint8_t>(did >> 8), static_cast<std::uint8_t>(did & 0xFF) };
    request.insert(request.end(), value.begin(), value.end());
    return request;
}

std::vector<std::uint8_t> DiagnosticSessionControl(std::uint8_t session)
{
    return { SID_DIAGNOSTIC_SESSION_CONTROL, session };
}

std::vector<std::uint8_t> TesterPresent(bool suppress_response)
{
    return { SID_TESTER_PRESENT, static_cast<std::uint8_t>(suppress_response ? 0x80 : 0x00) };
}
}

namespace
{
// Time between a "response pending" reply and whatever follows it. Wide enough
// that a tester polling for the next answer cannot mistake the two for one.
constexpr std::chrono::milliseconds RESPONSE_PENDING_GAP{ 150 };

std::vector<std::uint8_t> NegativeResponse(std::uint8_t service_id, std::uint8_t nrc)
{
    return { uds::NEGATIVE_RESPONSE, service_id, nrc };
}

// !\brief The positive response service identifier matching a request.
constexpr std::uint8_t PositiveResponse(std::uint8_t service_id)
{
    return static_cast<std::uint8_t>(service_id + uds::POSITIVE_RESPONSE_OFFSET);
}
}

UdsEcuSimulator::UdsEcuSimulator(std::uint32_t request_id, std::uint32_t response_id) :
    m_requestId(request_id), m_responseId(response_id)
{
    isotp_init_link(&m_link, m_responseId, m_sendBuffer, static_cast<std::uint16_t>(sizeof(m_sendBuffer)),
        m_receiveBuffer, static_cast<std::uint16_t>(sizeof(m_receiveBuffer)));
    isotp_set_callbacks(&m_link, this, &UdsEcuSimulator::SendCanFrame, &UdsEcuSimulator::Milliseconds);
}

int UdsEcuSimulator::SendCanFrame(void* context, std::uint32_t arbitration_id, const std::uint8_t* data,
    std::uint8_t size)
{
    auto& ecu = *static_cast<UdsEcuSimulator*>(context);
    if(ecu.m_currentWriter == nullptr)
        return ISOTP_RET_ERROR;
    (*ecu.m_currentWriter)(arbitration_id, std::span<const std::uint8_t>(data, size));
    return ISOTP_RET_OK;
}

std::uint32_t UdsEcuSimulator::Milliseconds(void*)
{
    return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void UdsEcuSimulator::SetDidValue(std::uint16_t did, std::vector<std::uint8_t> value)
{
    std::scoped_lock lock(m_mutex);
    m_didValues[did] = std::move(value);
    m_didNegativeResponses.erase(did);
}

void UdsEcuSimulator::SetDidNegativeResponse(std::uint16_t did, std::uint8_t nrc)
{
    std::scoped_lock lock(m_mutex);
    m_didNegativeResponses[did] = nrc;
}

void UdsEcuSimulator::SetDidPendingReplies(std::uint16_t did, unsigned count)
{
    std::scoped_lock lock(m_mutex);
    m_didPendingReplies[did] = count;
}

void UdsEcuSimulator::RejectWriteWithNrc(std::uint16_t did, std::uint8_t nrc)
{
    std::scoped_lock lock(m_mutex);
    m_writeRejections[did] = nrc;
}

void UdsEcuSimulator::SetWritePendingReplies(std::uint16_t did, unsigned count)
{
    std::scoped_lock lock(m_mutex);
    m_writePendingReplies[did] = count;
}

void UdsEcuSimulator::SetSessionControlSilent(bool silent)
{
    std::scoped_lock lock(m_mutex);
    m_sessionControlSilent = silent;
}

void UdsEcuSimulator::SetSilent(bool silent)
{
    std::scoped_lock lock(m_mutex);
    m_silent = silent;
}

void UdsEcuSimulator::SetResponseDelay(std::chrono::milliseconds delay)
{
    std::scoped_lock lock(m_mutex);
    m_responseDelay = delay;
}

std::vector<std::vector<std::uint8_t>> UdsEcuSimulator::ReceivedRequests() const
{
    std::scoped_lock lock(m_mutex);
    return m_receivedRequests;
}

std::size_t UdsEcuSimulator::ReceivedRequestCount() const
{
    std::scoped_lock lock(m_mutex);
    return m_receivedRequests.size();
}

std::optional<std::vector<std::uint8_t>> UdsEcuSimulator::WrittenDid(std::uint16_t did) const
{
    std::scoped_lock lock(m_mutex);
    const auto it = m_writtenDids.find(did);
    if(it == m_writtenDids.end())
        return std::nullopt;
    return it->second;
}

std::uint8_t UdsEcuSimulator::ActiveSession() const
{
    std::scoped_lock lock(m_mutex);
    return m_session;
}

void UdsEcuSimulator::Schedule(std::vector<std::uint8_t> response, std::chrono::milliseconds extra_delay)
{
    const auto due = std::chrono::steady_clock::now() + m_responseDelay + extra_delay;
    m_scheduledResponses.push_back(ScheduledResponse{ std::move(response), due });
}

void UdsEcuSimulator::HandleRequest(std::span<const std::uint8_t> request)
{
    std::scoped_lock lock(m_mutex);
    m_receivedRequests.emplace_back(request.begin(), request.end());

    if(m_silent || request.empty())
        return;

    const std::uint8_t service_id = request[0];
    switch(service_id)
    {
        case uds::SID_DIAGNOSTIC_SESSION_CONTROL:
        {
            if(m_sessionControlSilent)
                return;
            if(request.size() < 2)
                return Schedule(NegativeResponse(service_id, uds::NRC_CONDITIONS_NOT_CORRECT));
            m_session = request[1];
            /* Positive response carries the session plus the P2 timing parameters. */
            Schedule(std::vector<std::uint8_t>{ PositiveResponse(service_id), m_session, 0x00, 0x32, 0x01, 0xF4 });
            return;
        }
        case uds::SID_READ_DATA_BY_IDENTIFIER:
        {
            if(request.size() < 3)
                return Schedule(NegativeResponse(service_id, uds::NRC_CONDITIONS_NOT_CORRECT));

            const std::uint16_t did = static_cast<std::uint16_t>((request[1] << 8) | request[2]);

            // A real ECU that answers 0x78 keeps the tester waiting before the
            // real answer follows. The gap has to be wide enough for the tester
            // to notice the pending reply first, otherwise the two answers
            // would be indistinguishable from a single one.
            unsigned pending_count = 0;
            const auto pending = m_didPendingReplies.find(did);
            if(pending != m_didPendingReplies.end() && pending->second > 0)
            {
                pending_count = pending->second;
                for(unsigned index = 0; index < pending_count; ++index)
                    Schedule(NegativeResponse(service_id, uds::NRC_RESPONSE_PENDING), RESPONSE_PENDING_GAP * index);
                m_didPendingReplies.erase(pending);
            }
            const auto answer_delay = RESPONSE_PENDING_GAP * pending_count;

            const auto negative = m_didNegativeResponses.find(did);
            if(negative != m_didNegativeResponses.end())
                return Schedule(NegativeResponse(service_id, negative->second), answer_delay);

            const auto value = m_didValues.find(did);
            if(value == m_didValues.end())
                return Schedule(NegativeResponse(service_id, uds::NRC_REQUEST_OUT_OF_RANGE), answer_delay);

            std::vector<std::uint8_t> response{ PositiveResponse(service_id), request[1], request[2] };
            response.insert(response.end(), value->second.begin(), value->second.end());
            return Schedule(std::move(response), answer_delay);
        }
        case uds::SID_WRITE_DATA_BY_IDENTIFIER:
        {
            if(request.size() < 4)
                return Schedule(NegativeResponse(service_id, uds::NRC_CONDITIONS_NOT_CORRECT));

            const std::uint16_t did = static_cast<std::uint16_t>((request[1] << 8) | request[2]);

            // A slow write is announced with 0x78 replies before the real
            // answer, exactly as a read is.
            unsigned pending_count = 0;
            const auto pending = m_writePendingReplies.find(did);
            if(pending != m_writePendingReplies.end() && pending->second > 0)
            {
                pending_count = pending->second;
                for(unsigned index = 0; index < pending_count; ++index)
                    Schedule(NegativeResponse(service_id, uds::NRC_RESPONSE_PENDING), RESPONSE_PENDING_GAP * index);
                m_writePendingReplies.erase(pending);
            }
            const auto answer_delay = RESPONSE_PENDING_GAP * pending_count;

            const auto rejection = m_writeRejections.find(did);
            if(rejection != m_writeRejections.end())
                return Schedule(NegativeResponse(service_id, rejection->second), answer_delay);

            if(m_session != uds::SESSION_EXTENDED)
                return Schedule(NegativeResponse(service_id, uds::NRC_SECURITY_ACCESS_DENIED), answer_delay);

            std::vector<std::uint8_t> written(request.begin() + 3, request.end());
            m_writtenDids[did] = written;
            m_didValues[did] = std::move(written);
            return Schedule(std::vector<std::uint8_t>{ PositiveResponse(service_id), request[1], request[2] },
                answer_delay);
        }
        case uds::SID_TESTER_PRESENT:
        {
            if(request.size() >= 2 && (request[1] & 0x80) != 0)
                return;  /* suppressPosRspMsgIndicationBit */
            return Schedule(std::vector<std::uint8_t>{ PositiveResponse(service_id), 0x00 });
        }
        default:
            return Schedule(NegativeResponse(service_id, uds::NRC_SERVICE_NOT_SUPPORTED));
    }
}

void UdsEcuSimulator::PumpIsoTp()
{
    isotp_poll(&m_link);

    if(m_link.send_status == ISOTP_SEND_STATUS_INPROGRESS)
        return;

    std::vector<std::uint8_t> next;
    {
        std::scoped_lock lock(m_mutex);
        if(m_scheduledResponses.empty() || std::chrono::steady_clock::now() < m_scheduledResponses.front().due)
            return;
        next = std::move(m_scheduledResponses.front().payload);
        m_scheduledResponses.pop_front();
    }

    isotp_send_with_id(&m_link, m_responseId, next.data(), static_cast<std::uint16_t>(next.size()));
    isotp_poll(&m_link);
}

void UdsEcuSimulator::OnBusFrame(const SimulatedCanFrame& frame, const CanBusWriter& writer)
{
    if(frame.id != m_requestId)
        return;

    m_currentWriter = &writer;

    isotp_on_can_message(&m_link, const_cast<std::uint8_t*>(frame.data.data()),
        static_cast<std::uint8_t>(frame.data.size()));

    std::uint16_t received_size = 0;
    if(isotp_receive(&m_link, m_requestBuffer, static_cast<std::uint16_t>(sizeof(m_requestBuffer)),
        &received_size) == ISOTP_RET_OK)
    {
        HandleRequest(std::span<const std::uint8_t>(m_requestBuffer, received_size));
    }

    PumpIsoTp();
    m_currentWriter = nullptr;
}

void UdsEcuSimulator::OnBusIdle(const CanBusWriter& writer)
{
    m_currentWriter = &writer;
    PumpIsoTp();
    m_currentWriter = nullptr;
}
}
