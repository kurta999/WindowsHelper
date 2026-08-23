// End-to-end tests for ISO-TP segmentation and the UDS packets carried on it.
//
// Both ends run the real libs/isotp stack: CanEntryHandler on the application
// side, the ECU simulator on the bus side. Everything between them is real -
// the CAN wire codec, the loopback socket and the transport worker threads - so
// a multi frame transfer here performs an actual first frame / flow control /
// consecutive frame handshake.

#include "support/CanBusSimulator.hpp"
#include "support/SerialLinkSupervisor.hpp"
#include "support/TestLoaders.hpp"
#include "support/UdsEcuSimulator.hpp"

#include "platform/SystemClock.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <numeric>
#include <thread>

using namespace e2e;

namespace
{
constexpr std::uint32_t ECU_REQUEST_ID = 0x8AB;
constexpr std::uint32_t ECU_RESPONSE_ID = 0x7DA;

/* ISO-TP protocol control information, high nibble of the first payload byte. */
constexpr std::uint8_t PCI_SINGLE_FRAME = 0x00;
constexpr std::uint8_t PCI_FIRST_FRAME = 0x10;
constexpr std::uint8_t PCI_CONSECUTIVE_FRAME = 0x20;
constexpr std::uint8_t PCI_FLOW_CONTROL = 0x30;

// !\brief Collects the ISO-TP payloads the CAN entry handler reassembles.
class RecordingCanObserver final : public ICanObserver
{
public:
    void OnFrameOnBus(std::uint32_t, std::uint8_t*, std::uint16_t) override {}

    void OnIsoTpDataReceived(std::uint32_t frame_id, const std::uint8_t* data, std::uint16_t size) override
    {
        std::scoped_lock lock(m_mutex);
        m_payloads.push_back(std::vector<std::uint8_t>(data, data + size));
        m_lastFrameId = frame_id;
    }

    [[nodiscard]] std::vector<std::vector<std::uint8_t>> Payloads() const
    {
        std::scoped_lock lock(m_mutex);
        return m_payloads;
    }

    [[nodiscard]] std::size_t PayloadCount() const
    {
        std::scoped_lock lock(m_mutex);
        return m_payloads.size();
    }

    [[nodiscard]] std::uint32_t LastFrameId() const
    {
        std::scoped_lock lock(m_mutex);
        return m_lastFrameId;
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::vector<std::uint8_t>> m_payloads;
    std::uint32_t m_lastFrameId = 0;
};

// !\brief The application side of a UDS session: live transport, handler and ISO-TP link.
class UdsFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        bus = std::make_unique<CanBusSimulator>(CanWire::Stm32);
        ecu = std::make_unique<UdsEcuSimulator>(ECU_REQUEST_ID, ECU_RESPONSE_ID);
        bus->AddNode(*ecu);
        server = std::make_unique<TcpWireServer>(*bus);

        port = std::make_unique<CanSerialPort>();
        port->SetDeviceType(CanDeviceType::STM32);
        port->SetTcp(true);
        port->SetTcpIp("127.0.0.1");
        port->SetTcpPort(server->Port());
        port->SetEnabled(true);
        port->Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(*port);
        ASSERT_TRUE(WaitUntil([this]() { return server->IsConnected() && port->IsOpen(); }))
            << "the CAN transport never connected";

        handler = std::make_unique<CanEntryHandler>(entry_loader, rx_loader, mapping_loader, *port, clock);
        handler->SetDefaultEcuId(ECU_REQUEST_ID);
        handler->SetIsoTpResponseFrame(ECU_RESPONSE_ID);
        handler->RegisterObserver(&observer);
        handler->Init();
    }

    void TearDown() override
    {
        if(handler)
            handler->UnregisterObserver(&observer);
        handler.reset();
        if(port)
            port->DeInitInternal();
        supervisor.reset();
        port.reset();
        server.reset();
        bus.reset();
        ecu.reset();
    }

    // !\brief Sends a UDS request and waits for the reassembled answer.
    [[nodiscard]] bool Request(std::vector<std::uint8_t> request, std::chrono::milliseconds timeout = 5s)
    {
        const std::size_t before = observer.PayloadCount();
        handler->SendIsoTpFrame(ECU_REQUEST_ID, request.data(), static_cast<std::uint16_t>(request.size()));
        return WaitUntil([this, before]() { return observer.PayloadCount() > before; }, timeout);
    }

    [[nodiscard]] std::vector<std::uint8_t> LastResponse() const
    {
        const auto payloads = observer.Payloads();
        return payloads.empty() ? std::vector<std::uint8_t>{} : payloads.back();
    }

    // !\brief Frames the host put on the bus, filtered to the request identifier.
    [[nodiscard]] std::vector<SimulatedCanFrame> HostFrames() const
    {
        std::vector<SimulatedCanFrame> result;
        for(const auto& frame : bus->ReceivedFrames())
        {
            if(frame.id == ECU_REQUEST_ID)
                result.push_back(frame);
        }
        return result;
    }

    std::unique_ptr<CanBusSimulator> bus;
    std::unique_ptr<UdsEcuSimulator> ecu;
    std::unique_ptr<TcpWireServer> server;
    std::unique_ptr<CanSerialPort> port;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
    std::unique_ptr<CanEntryHandler> handler;
    InMemoryCanEntryLoader entry_loader;
    InMemoryCanRxEntryLoader rx_loader;
    InMemoryCanMappingLoader mapping_loader;
    SystemClock clock;
    RecordingCanObserver observer;
};
}

TEST_F(UdsFixture, ADiagnosticSessionControlRequestFitsInASingleFrame)
{
    ASSERT_TRUE(Request(uds_request::DiagnosticSessionControl(uds::kExtendedDiagnosticSession)))
        << "the ECU never answered the session request";

    const auto response = LastResponse();
    ASSERT_GE(response.size(), 2u);
    EXPECT_EQ(response[0], 0x50) << "expected a positive response to service 0x10";
    EXPECT_EQ(response[1], uds::kExtendedDiagnosticSession);
    EXPECT_EQ(ecu->ActiveSession(), uds::kExtendedDiagnosticSession);
    EXPECT_EQ(observer.LastFrameId(), ECU_RESPONSE_ID);

    const auto frames = HostFrames();
    ASSERT_EQ(frames.size(), 1u) << "a two byte request must not be segmented";
    EXPECT_EQ(frames[0].data[0] & 0xF0, PCI_SINGLE_FRAME);
    EXPECT_EQ(frames[0].data[0] & 0x0F, 2) << "the single frame length nibble must match the payload";
    EXPECT_EQ(frames[0].data[1], uds::kDiagnosticSessionControl);
    EXPECT_EQ(frames[0].data[2], uds::kExtendedDiagnosticSession);
}

TEST_F(UdsFixture, AShortDidIsReadWithASingleFrameExchange)
{
    ecu->SetDidValue(0xF190, { 0x01, 0x02, 0x03 });

    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0xF190)));

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 6u);
    EXPECT_EQ(response[0], 0x62);
    EXPECT_EQ(response[1], 0xF1);
    EXPECT_EQ(response[2], 0x90);
    EXPECT_EQ(std::vector<std::uint8_t>(response.begin() + 3, response.end()),
        (std::vector<std::uint8_t>{ 0x01, 0x02, 0x03 }));
}

TEST_F(UdsFixture, ALongDidResponseIsSegmentedAndReassembled)
{
    // 64 payload bytes plus the three byte UDS header do not fit in one CAN
    // frame, so the ECU has to segment and the tester has to send flow control.
    std::vector<std::uint8_t> value(64);
    std::iota(value.begin(), value.end(), static_cast<std::uint8_t>(0x40));
    ecu->SetDidValue(0xF18C, value);

    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0xF18C), 10s))
        << "the segmented response never completed";

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), value.size() + 3) << "reassembled: " << ToHex(response);
    EXPECT_EQ(response[0], 0x62);
    EXPECT_EQ(std::vector<std::uint8_t>(response.begin() + 3, response.end()), value);

    // The tester must have answered the first frame with a flow control frame.
    const auto frames = HostFrames();
    const bool sent_flow_control = std::any_of(frames.begin(), frames.end(), [](const auto& frame)
    {
        return !frame.data.empty() && (frame.data[0] & 0xF0) == PCI_FLOW_CONTROL;
    });
    EXPECT_TRUE(sent_flow_control) << "no flow control frame was put on the bus";

    // And the ECU must have segmented: one first frame plus consecutive frames.
    std::size_t first_frames = 0;
    std::size_t consecutive_frames = 0;
    for(const auto& frame : bus->SentFrames())
    {
        if(frame.id != ECU_RESPONSE_ID || frame.data.empty())
            continue;
        if((frame.data[0] & 0xF0) == PCI_FIRST_FRAME)
            ++first_frames;
        else if((frame.data[0] & 0xF0) == PCI_CONSECUTIVE_FRAME)
            ++consecutive_frames;
    }
    EXPECT_EQ(first_frames, 1u) << "the ECU should have opened the transfer with one first frame";
    EXPECT_GE(consecutive_frames, 9u) << "67 bytes need at least nine consecutive frames";
}

TEST_F(UdsFixture, ALongWriteRequestIsSegmentedByTheTester)
{
    ASSERT_TRUE(Request(uds_request::DiagnosticSessionControl(uds::kExtendedDiagnosticSession)));

    std::vector<std::uint8_t> value(32);
    std::iota(value.begin(), value.end(), static_cast<std::uint8_t>(0x80));

    ASSERT_TRUE(Request(uds_request::WriteDataByIdentifier(0x4711, value), 10s))
        << "the segmented write never completed";

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 3u);
    EXPECT_EQ(response[0], 0x6E);
    EXPECT_EQ(response[1], 0x47);
    EXPECT_EQ(response[2], 0x11);

    const auto written = ecu->WrittenDid(0x4711);
    ASSERT_TRUE(written.has_value()) << "the ECU never received the value";
    EXPECT_EQ(*written, value);

    const auto frames = HostFrames();
    const bool sent_first_frame = std::any_of(frames.begin(), frames.end(), [](const auto& frame)
    {
        return !frame.data.empty() && (frame.data[0] & 0xF0) == PCI_FIRST_FRAME;
    });
    const bool sent_consecutive_frame = std::any_of(frames.begin(), frames.end(), [](const auto& frame)
    {
        return !frame.data.empty() && (frame.data[0] & 0xF0) == PCI_CONSECUTIVE_FRAME;
    });
    EXPECT_TRUE(sent_first_frame) << "the tester never sent a first frame";
    EXPECT_TRUE(sent_consecutive_frame) << "the tester never sent a consecutive frame";
}

TEST_F(UdsFixture, TheValueWrittenByTheTesterCanBeReadBack)
{
    ASSERT_TRUE(Request(uds_request::DiagnosticSessionControl(uds::kExtendedDiagnosticSession)));

    const std::vector<std::uint8_t> value{ 0xC0, 0xFF, 0xEE };
    ASSERT_TRUE(Request(uds_request::WriteDataByIdentifier(0x2001, value)));
    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0x2001)));

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 6u);
    EXPECT_EQ(response[0], 0x62);
    EXPECT_EQ(std::vector<std::uint8_t>(response.begin() + 3, response.end()), value);
}

TEST_F(UdsFixture, AnUnknownDidIsRejectedWithRequestOutOfRange)
{
    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0xDEAD)));

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 3u);
    EXPECT_EQ(response[0], uds::kNegativeResponse);
    EXPECT_EQ(response[1], uds::kReadDataByIdentifier);
    EXPECT_EQ(response[2], uds::kRequestOutOfRange);
}

TEST_F(UdsFixture, AnUnsupportedServiceIsRejected)
{
    ASSERT_TRUE(Request({ 0x27, 0x01 }));  /* SecurityAccess, which the ECU does not implement */

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 3u);
    EXPECT_EQ(response[0], uds::kNegativeResponse);
    EXPECT_EQ(response[1], 0x27);
    EXPECT_EQ(response[2], uds::kServiceNotSupported);
}

TEST_F(UdsFixture, AWriteOutsideTheExtendedSessionIsDenied)
{
    ASSERT_TRUE(Request(uds_request::WriteDataByIdentifier(0x3001, std::vector<std::uint8_t>{ 0x01 })));

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 3u);
    EXPECT_EQ(response[0], uds::kNegativeResponse);
    EXPECT_EQ(response[2], uds::kSecurityAccessDenied);
    EXPECT_FALSE(ecu->WrittenDid(0x3001).has_value());
}

TEST_F(UdsFixture, ResponsePendingRepliesArriveBeforeTheRealAnswer)
{
    ecu->SetDidValue(0x1234, { 0xAB });
    ecu->SetDidPendingReplies(0x1234, 2);

    // Three answers in total: two 0x78 and then the value.
    handler->SendIsoTpFrame(ECU_REQUEST_ID, uds_request::ReadDataByIdentifier(0x1234).data(), 3);
    ASSERT_TRUE(WaitUntil([this]() { return observer.PayloadCount() >= 3; }, 10s))
        << "only " << observer.PayloadCount() << " of 3 answers arrived";

    const auto payloads = observer.Payloads();
    EXPECT_EQ(payloads[0], (std::vector<std::uint8_t>{ uds::kNegativeResponse,
        uds::kReadDataByIdentifier, uds::kResponsePending }));
    EXPECT_EQ(payloads[1], payloads[0]);
    EXPECT_EQ(payloads[2], (std::vector<std::uint8_t>{ 0x62, 0x12, 0x34, 0xAB }));
}

TEST_F(UdsFixture, ATesterPresentRequestWithSuppressedResponseIsNotAnswered)
{
    ASSERT_TRUE(Request(uds_request::TesterPresent(false)));
    EXPECT_EQ(LastResponse(), (std::vector<std::uint8_t>{ 0x7E, 0x00 }));

    const std::size_t before = observer.PayloadCount();
    auto suppressed = uds_request::TesterPresent(true);
    handler->SendIsoTpFrame(ECU_REQUEST_ID, suppressed.data(), static_cast<std::uint16_t>(suppressed.size()));

    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 2; }))
        << "the suppressed request never reached the ECU";
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(observer.PayloadCount(), before) << "a suppressed request must stay unanswered";
}

TEST_F(UdsFixture, ASilentEcuLeavesTheTesterWithoutAnAnswer)
{
    ecu->SetSilent(true);

    auto request = uds_request::ReadDataByIdentifier(0xF190);
    handler->SendIsoTpFrame(ECU_REQUEST_ID, request.data(), static_cast<std::uint16_t>(request.size()));

    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }))
        << "the request never reached the ECU";
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(observer.PayloadCount(), 0u);
}

/* --- Corner cases --- */

TEST_F(UdsFixture, TheSingleFrameBoundaryIsSevenPayloadBytes)
{
    // Seven bytes still fit beside the one byte protocol control information;
    // the eighth forces the tester into a segmented transfer.
    const std::vector<std::uint8_t> seven{ 0x3E, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05 };
    handler->SendIsoTpFrame(ECU_REQUEST_ID, const_cast<std::uint8_t*>(seven.data()), 7);
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }));

    auto frames = HostFrames();
    ASSERT_FALSE(frames.empty());
    EXPECT_EQ(frames[0].data[0] & 0xF0, PCI_SINGLE_FRAME);
    EXPECT_EQ(frames[0].data[0] & 0x0F, 7) << "seven bytes are the largest single frame";

    std::vector<std::uint8_t> eight{ 0x3E, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 };
    handler->SendIsoTpFrame(ECU_REQUEST_ID, eight.data(), 8);
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 2; }, 10s));

    frames = HostFrames();
    const bool used_first_frame = std::any_of(frames.begin(), frames.end(), [](const auto& frame)
    {
        return !frame.data.empty() && (frame.data[0] & 0xF0) == PCI_FIRST_FRAME;
    });
    EXPECT_TRUE(used_first_frame) << "the eighth byte must push the request into a first frame";
    EXPECT_EQ(ecu->ReceivedRequests()[1], eight);
}

TEST_F(UdsFixture, ATransferLongerThanOneSequenceNumberCycleIsReassembled)
{
    // The consecutive frame counter is four bits wide, so a payload needing
    // more than fifteen of them exercises the wraparound back to zero.
    std::vector<std::uint8_t> value(300);
    for(std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(index & 0xFF);
    ecu->SetDidValue(0x7000, value);

    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0x7000), 20s))
        << "the long transfer never completed";

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), value.size() + 3) << "reassembled " << response.size() << " bytes";
    EXPECT_EQ(std::vector<std::uint8_t>(response.begin() + 3, response.end()), value);

    std::size_t consecutive_frames = 0;
    for(const auto& frame : bus->SentFrames())
    {
        if(frame.id == ECU_RESPONSE_ID && !frame.data.empty() &&
            (frame.data[0] & 0xF0) == PCI_CONSECUTIVE_FRAME)
            ++consecutive_frames;
    }
    EXPECT_GT(consecutive_frames, 15u) << "the sequence number never wrapped";
}

TEST_F(UdsFixture, UnrelatedBusTrafficDuringASegmentedTransferIsIgnored)
{
    std::vector<std::uint8_t> value(64);
    std::iota(value.begin(), value.end(), static_cast<std::uint8_t>(1));
    ecu->SetDidValue(0x7100, value);

    // Chatter on other identifiers while the transfer runs. The ISO-TP link
    // only listens on its own response id and must not be disturbed.
    std::atomic_bool chattering{ true };
    std::thread noise([this, &chattering]()
    {
        while(chattering.load())
        {
            bus->InjectFrame(0x555, std::vector<std::uint8_t>{ 0x21, 0xFF, 0xFF });
            std::this_thread::sleep_for(2ms);
        }
    });

    const bool answered = Request(uds_request::ReadDataByIdentifier(0x7100), 20s);
    chattering = false;
    noise.join();

    ASSERT_TRUE(answered) << "the segmented transfer did not survive the bus chatter";
    const auto response = LastResponse();
    ASSERT_EQ(response.size(), value.size() + 3);
    EXPECT_EQ(std::vector<std::uint8_t>(response.begin() + 3, response.end()), value);
}

TEST_F(UdsFixture, AResponseOnAnotherIdentifierIsNotTakenForOurs)
{
    // An ECU answering on the wrong id looks like traffic for somebody else.
    const std::vector<std::uint8_t> impostor{ 0x03, 0x62, 0xF1, 0x90 };
    bus->InjectFrame(ECU_RESPONSE_ID + 1, impostor);

    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(observer.PayloadCount(), 0u) << "a frame on a foreign id was reassembled";

    // The link still works for a real exchange afterwards.
    ecu->SetDidValue(0xF190, { 0x01 });
    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0xF190)));
    EXPECT_EQ(LastResponse().back(), 0x01);
}

TEST_F(UdsFixture, ARequestSentWhileTheEcuIsSilentDoesNotBlockTheNextOne)
{
    ecu->SetSilent(true);
    auto lost = uds_request::ReadDataByIdentifier(0xF190);
    handler->SendIsoTpFrame(ECU_REQUEST_ID, lost.data(), static_cast<std::uint16_t>(lost.size()));
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }));

    ecu->SetSilent(false);
    ecu->SetDidValue(0xF190, { 0x42 });

    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0xF190), 10s))
        << "the link stayed stuck after an unanswered request";
    EXPECT_EQ(LastResponse().back(), 0x42);
}

TEST_F(UdsFixture, AnEmptyDidValueYieldsAHeaderOnlyResponse)
{
    ecu->SetDidValue(0x7200, {});

    ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(0x7200)));

    const auto response = LastResponse();
    ASSERT_EQ(response.size(), 3u) << "expected just the positive response and the DID";
    EXPECT_EQ(response[0], 0x62);
    EXPECT_EQ(response[1], 0x72);
    EXPECT_EQ(response[2], 0x00);
}

TEST_F(UdsFixture, ConsecutiveRequestsOnTheSameLinkStayInStep)
{
    ecu->SetDidValue(0x0001, { 0x11 });
    ecu->SetDidValue(0x0002, { 0x22 });
    ecu->SetDidValue(0x0003, { 0x33 });

    for(std::uint16_t did = 1; did <= 3; ++did)
        ASSERT_TRUE(Request(uds_request::ReadDataByIdentifier(did))) << "DID " << did << " went unanswered";

    const auto payloads = observer.Payloads();
    ASSERT_EQ(payloads.size(), 3u);
    EXPECT_EQ(payloads[0].back(), 0x11);
    EXPECT_EQ(payloads[1].back(), 0x22);
    EXPECT_EQ(payloads[2].back(), 0x33);
}
