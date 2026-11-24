// End-to-end tests for the CAN transport.
//
// The real CanSerialPort, its wire-protocol strategy (STM32 binary or Lawicel
// ASCII) and the SerialPortBase worker thread are wired to a simulated CAN
// adapter over a loopback socket. A frame handed to CanSerialPort::Send has to
// survive encoding, the socket, the simulator's independent decoder, the reply
// path and the production decoder before the assertions see it.

#include "support/CanBusSimulator.hpp"
#include "support/SerialLinkSupervisor.hpp"
#include "support/SerialWireLink.hpp"
#include "support/TestLoaders.hpp"

#include "platform/SystemClock.hpp"

#include <gtest/gtest.h>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <string>
#include <vector>

using namespace e2e;

namespace
{
// !\brief Records what the transport reports upwards.
class RecordingCanListener final : public ICanTransportListener
{
public:
    void OnFrameSent(std::uint32_t frame_id, std::uint8_t data_len, std::uint8_t* data) override
    {
        std::scoped_lock lock(m_mutex);
        m_sent.push_back(SimulatedCanFrame{ frame_id, { data, data + data_len } });
    }

    void OnFrameReceived(std::uint32_t frame_id, std::uint8_t data_len, std::uint8_t* data) override
    {
        std::scoped_lock lock(m_mutex);
        m_received.push_back(SimulatedCanFrame{ frame_id, { data, data + data_len } });
    }

    [[nodiscard]] std::vector<SimulatedCanFrame> Sent() const
    {
        std::scoped_lock lock(m_mutex);
        return m_sent;
    }

    [[nodiscard]] std::vector<SimulatedCanFrame> Received() const
    {
        std::scoped_lock lock(m_mutex);
        return m_received;
    }

    [[nodiscard]] std::size_t ReceivedCount() const
    {
        std::scoped_lock lock(m_mutex);
        return m_received.size();
    }

private:
    mutable std::mutex m_mutex;
    std::vector<SimulatedCanFrame> m_sent;
    std::vector<SimulatedCanFrame> m_received;
};

// !\brief A live CanSerialPort talking to a simulated adapter over the loopback interface.
class CanTransportFixture
{
public:
    CanTransportFixture(CanWire wire, CanDeviceType device_type) :
        bus(wire), server(bus)
    {
        port.SetDeviceType(device_type);
        port.SetTcp(true);
        port.SetTcpIp("127.0.0.1");
        port.SetTcpPort(server.Port());
        port.SetEnabled(true);
        port.SetListener(&listener);
        port.Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(port);
    }

    ~CanTransportFixture()
    {
        supervisor.reset();
        port.SetListener(nullptr);
        port.DeInitInternal();
    }

    [[nodiscard]] bool WaitForLink()
    {
        return WaitUntil([this]() { return server.IsConnected() && port.IsOpen(); });
    }

    CanBusSimulator bus;
    TcpWireServer server;
    RecordingCanListener listener;
    CanSerialPort port;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
};

class CanTransportE2ETest : public ::testing::TestWithParam<CanWire>
{
protected:
    void SetUp() override
    {
        const auto wire = GetParam();
        const auto device_type = wire == CanWire::Stm32 ? CanDeviceType::STM32 : CanDeviceType::LAWICEL;
        fixture = std::make_unique<CanTransportFixture>(wire, device_type);
        ASSERT_TRUE(fixture->WaitForLink()) << "the transport never connected to the simulated adapter";
    }

    void TearDown() override
    {
        fixture.reset();
    }

    CanBusSimulator& Bus() { return fixture->bus; }
    CanSerialPort& Port() { return fixture->port; }
    RecordingCanListener& Listener() { return fixture->listener; }

    // !\brief Puts an echoing device on the bus. The node is a member so it
    // outlives the simulator that holds a pointer to it.
    void AttachEcho(std::uint32_t id_offset)
    {
        echo.SetIdOffset(id_offset);
        Bus().AddNode(echo);
    }

    std::unique_ptr<CanTransportFixture> fixture;
    EchoCanNode echo;
};
}

TEST_P(CanTransportE2ETest, AFrameSentByTheApplicationArrivesOnTheBus)
{
    const std::vector<std::uint8_t> payload{ 0xDE, 0xAD, 0xBE, 0xEF };

    Port().Send(0x123, payload);

    ASSERT_TRUE(WaitUntil([this]() { return Bus().ReceivedFrameCount() >= 1; }))
        << "the frame never reached the bus";
    const auto frames = Bus().ReceivedFrames();
    EXPECT_EQ(frames[0].id, 0x123u);
    EXPECT_EQ(frames[0].data, payload);
}

TEST_P(CanTransportE2ETest, AFrameOnTheBusIsDeliveredToTheApplication)
{
    const std::vector<std::uint8_t> payload{ 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };

    Bus().InjectFrame(0x456, payload);

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 1; }))
        << "the frame never reached the application";
    const auto frames = Listener().Received();
    EXPECT_EQ(frames[0].id, 0x456u);
    EXPECT_EQ(frames[0].data, payload);
}

TEST_P(CanTransportE2ETest, AnEchoingDeviceRoundTripsEveryPayloadLength)
{
    AttachEcho(0x100);

    for(std::uint8_t length = 1; length <= 8; ++length)
    {
        std::vector<std::uint8_t> payload(length);
        for(std::uint8_t index = 0; index < length; ++index)
            payload[index] = static_cast<std::uint8_t>(0xA0 + index);

        Port().Send(0x200u + length, payload);
    }

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 8; }))
        << "only " << Listener().ReceivedCount() << " of 8 echoes came back";

    const auto received = Listener().Received();
    for(std::uint8_t length = 1; length <= 8; ++length)
    {
        const auto& frame = received[length - 1];
        EXPECT_EQ(frame.id, 0x300u + length);
        ASSERT_EQ(frame.data.size(), length);
        EXPECT_EQ(frame.data[0], 0xA0);
    }
}

TEST_P(CanTransportE2ETest, ExtendedIdentifiersSurviveTheRoundTrip)
{
    AttachEcho(0);
    const std::vector<std::uint8_t> payload{ 0x11, 0x22 };

    Port().Send(0x18DAF110, payload);

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 1; }));
    EXPECT_EQ(Listener().Received()[0].id, 0x18DAF110u);
    EXPECT_EQ(Listener().Received()[0].data, payload);
}

TEST_P(CanTransportE2ETest, ABurstOfFramesArrivesCompleteAndInOrder)
{
    constexpr int burst_size = 25;
    for(int index = 0; index < burst_size; ++index)
    {
        const std::vector<std::uint8_t> payload{ static_cast<std::uint8_t>(index) };
        Port().Send(0x400, payload);
    }

    ASSERT_TRUE(WaitUntil([this]() { return Bus().ReceivedFrameCount() >= burst_size; },
        std::chrono::seconds(10))) << "only " << Bus().ReceivedFrameCount() << " frames of the burst arrived";

    const auto frames = Bus().ReceivedFrames();
    for(int index = 0; index < burst_size; ++index)
    {
        EXPECT_EQ(frames[static_cast<std::size_t>(index)].id, 0x400u);
        ASSERT_EQ(frames[static_cast<std::size_t>(index)].data.size(), 1u);
        EXPECT_EQ(frames[static_cast<std::size_t>(index)].data[0], static_cast<std::uint8_t>(index));
    }
}

TEST_P(CanTransportE2ETest, NoiseOnTheWireDoesNotStopTheNextValidFrame)
{
    const std::vector<std::uint8_t> payload{ 0x77 };

    // Real adapters emit partial frames and garbage after a reset. The decoder
    // has to resynchronise rather than block on it.
    const std::vector<std::uint8_t> noise{ 0xAA, 0xBB, 0x00, 0x5A, 0x5A, 0x5A, 0x0D };
    Bus().InjectRawBytes(noise);
    Bus().InjectFrame(0x321, payload);

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 1; }));
    const auto frames = Listener().Received();
    EXPECT_EQ(frames.back().id, 0x321u);
    EXPECT_EQ(frames.back().data, payload);
}

TEST_P(CanTransportE2ETest, TheTransportReportsEveryFrameItSends)
{
    Port().Send(0x555, std::vector<std::uint8_t>{ 0x01 });

    ASSERT_TRUE(WaitUntil([this]() { return !Listener().Sent().empty(); }));
    EXPECT_EQ(Listener().Sent()[0].id, 0x555u);
}

/* --- Corner cases --- */

TEST_P(CanTransportE2ETest, AFrameSplitAcrossTwoReadsIsStillDecoded)
{
    // The wire format arrives as a byte stream, so a frame can land in two
    // pieces. The decoder has to hold the first half until the rest turns up.
    const std::vector<std::uint8_t> payload{ 0x0F, 0x1E, 0x2D };
    const auto encoded = Bus().EncodeFrameForHost(0x321, payload);
    ASSERT_GT(encoded.size(), 2u);

    const std::size_t split = encoded.size() / 2;
    Bus().InjectRawBytes(std::span<const std::uint8_t>(encoded).first(split));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(Listener().ReceivedCount(), 0u) << "half a frame must not be delivered";

    Bus().InjectRawBytes(std::span<const std::uint8_t>(encoded).subspan(split));

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 1; }))
        << "the frame was lost when it arrived in two pieces";
    EXPECT_EQ(Listener().Received()[0].id, 0x321u);
    EXPECT_EQ(Listener().Received()[0].data, payload);
}

TEST_P(CanTransportE2ETest, AFrameWithoutPayloadNeverReachesTheBus)
{
    // CanSerialPort drops empty frames rather than queueing them, so nothing
    // should show up on the wire at all.
    Port().Send(0x123, std::span<const std::uint8_t>{});
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(Bus().ReceivedFrameCount(), 0u);

    // The transport must still be usable afterwards.
    const std::vector<std::uint8_t> payload{ 0x01 };
    Port().Send(0x124, payload);
    ASSERT_TRUE(WaitUntil([this]() { return Bus().ReceivedFrameCount() >= 1; }));
    EXPECT_EQ(Bus().ReceivedFrames()[0].id, 0x124u);
}

TEST_P(CanTransportE2ETest, TheIdentifierWidthSwitchesAtTheStandardFrameLimit)
{
    const std::vector<std::uint8_t> payload{ 0x5A };

    Port().Send(0x7FF, payload);   /* Largest standard identifier */
    Port().Send(0x800, payload);   /* First extended identifier */

    ASSERT_TRUE(WaitUntil([this]() { return Bus().ReceivedFrameCount() >= 2; }, std::chrono::seconds(10)));
    const auto frames = Bus().ReceivedFrames();
    EXPECT_EQ(frames[0].id, 0x7FFu);
    EXPECT_EQ(frames[1].id, 0x800u);
}

TEST_P(CanTransportE2ETest, TrafficArrivingWithNoListenerAttachedIsHarmless)
{
    Port().SetListener(nullptr);
    Bus().InjectFrame(0x456, std::vector<std::uint8_t>{ 0x01, 0x02 });
    std::this_thread::sleep_for(100ms);

    // Re-attaching has to pick the traffic up again.
    Port().SetListener(&fixture->listener);
    Bus().InjectFrame(0x457, std::vector<std::uint8_t>{ 0x03 });

    ASSERT_TRUE(WaitUntil([this]() { return Listener().ReceivedCount() >= 1; }));
    EXPECT_EQ(Listener().Received().back().id, 0x457u);
}

TEST_P(CanTransportE2ETest, TheTransportRecoversAfterTheAdapterDropsTheConnection)
{
    const SimulatedCanFrame first_tx{0x101, {0x01}};
    const SimulatedCanFrame first_rx{0x201, {0x02}};
    Port().Send(first_tx.id, first_tx.data);
    Bus().InjectFrame(first_rx.id, first_rx.data);
    ASSERT_TRUE(WaitUntil([&]()
    {
        return Bus().ReceivedFrameCount() >= 1 && Listener().ReceivedCount() >= 1;
    }, 10s));

    const auto connections = fixture->server.AcceptedConnections();
    fixture->server.DropConnection();
    ASSERT_TRUE(WaitUntil([&]()
    {
        return fixture->server.AcceptedConnections() > connections && fixture->server.IsConnected() && Port().IsOpen();
    }, 15s)) << "the transport never reconnected";

    const SimulatedCanFrame second_tx{0x102, {0x00, 0xff}};
    const SimulatedCanFrame second_rx{0x202, {0x0d, 0x03}};
    Port().Send(second_tx.id, second_tx.data);
    Bus().InjectFrame(second_rx.id, second_rx.data);
    ASSERT_TRUE(WaitUntil([&]()
    {
        return Bus().ReceivedFrameCount() >= 2 && Listener().ReceivedCount() >= 2;
    }, 10s)) << "traffic did not resume in both directions";
    EXPECT_EQ(Bus().ReceivedFrames(), (std::vector{first_tx, second_tx}));
    EXPECT_EQ(Listener().Received(), (std::vector{first_rx, second_rx}));
}

TEST_P(CanTransportE2ETest, AFrameLongerThanTheBusAllowsIsTruncatedRatherThanRejected)
{
    // CanSerialPort clamps to the eight byte CAN limit instead of dropping the
    // frame, so the first eight bytes have to reach the bus intact.
    const std::vector<std::uint8_t> oversized{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };

    Port().Send(0x333, oversized);

    ASSERT_TRUE(WaitUntil([this]() { return Bus().ReceivedFrameCount() >= 1; }));
    const auto frame = Bus().ReceivedFrames()[0];
    ASSERT_EQ(frame.data.size(), 8u);
    EXPECT_EQ(frame.data, (std::vector<std::uint8_t>{ 1, 2, 3, 4, 5, 6, 7, 8 }));
}

INSTANTIATE_TEST_SUITE_P(WireProtocols, CanTransportE2ETest,
    ::testing::Values(CanWire::Stm32, CanWire::Lawicel),
    [](const ::testing::TestParamInfo<CanWire>& info)
    {
        return info.param == CanWire::Stm32 ? "Stm32" : "Lawicel";
    });

namespace
{
class CanSerialE2ETest : public ::testing::TestWithParam<CanWire> {};
}

TEST_P(CanSerialE2ETest, RoundTripsBinaryPayloadsThroughTheSerialAdapter)
{
    const auto host_port = SerialPortFromEnvironment("WINDOWSHELPER_E2E_CAN_HOST_PORT");
    const auto adapter_port = SerialPortFromEnvironment("WINDOWSHELPER_E2E_CAN_ADAPTER_PORT");
    if(!host_port || !adapter_port)
        GTEST_SKIP() << "Supply a virtual serial pair for the CAN adapter.";

    constexpr unsigned baud = 115200;
    EchoCanNode echo;
    CanBusSimulator bus(GetParam());
    bus.AddNode(echo);
    SerialWireLink adapter(*adapter_port, baud, bus);
    ASSERT_TRUE(adapter.IsOpen());

    RecordingCanListener listener;
    CanSerialPort port;
    port.SetDeviceType(GetParam() == CanWire::Stm32 ? CanDeviceType::STM32 : CanDeviceType::LAWICEL);
    port.SetSerialDevicePath(SerialDeviceName(*host_port));
    port.SetBaudrate(baud);
    port.SetListener(&listener);
    port.Init();
    SerialLinkSupervisor supervisor(port);
    ASSERT_TRUE(WaitUntil([&]() { return port.IsOpen(); }));
    EXPECT_EQ(port.GetBaudrate(), baud);

    const SimulatedCanFrame sent{0x18daf101, {0x00, 0x0a, 0x0d, 0x11, 0x13, 0x7f, 0x80, 0xff}};
    port.Send(sent.id, sent.data);
    ASSERT_TRUE(WaitUntil([&]() { return listener.ReceivedCount() >= 1; }));
    EXPECT_EQ(bus.ReceivedFrames(), (std::vector{sent}));
    EXPECT_EQ(listener.Received(), (std::vector{SimulatedCanFrame{sent.id + 0x100, sent.data}}));
    if(GetParam() == CanWire::Lawicel)
    {
        EXPECT_TRUE(bus.SawLawicelChannelOpen());
    }
}

INSTANTIATE_TEST_SUITE_P(WireProtocols, CanSerialE2ETest,
    ::testing::Values(CanWire::Stm32, CanWire::Lawicel),
    [](const ::testing::TestParamInfo<CanWire>& info)
    {
        return info.param == CanWire::Stm32 ? "Stm32" : "Lawicel";
    });

TEST(CanTransportLawicelE2ETest, TheAdapterIsOpenedBeforeAnyTrafficIsSent)
{
    CanBusSimulator bus(CanWire::Lawicel);
    TcpWireServer server(bus);
    RecordingCanListener listener;
    CanSerialPort port;
    port.SetDeviceType(CanDeviceType::LAWICEL);
    port.SetTcp(true);
    port.SetTcpIp("127.0.0.1");
    port.SetTcpPort(server.Port());
    port.SetEnabled(true);
    port.SetListener(&listener);
    port.Init();
    SerialLinkSupervisor supervisor(port);
    ASSERT_TRUE(WaitUntil([&]() { return server.IsConnected() && port.IsOpen(); }));

    port.Send(0x123, std::vector<std::uint8_t>{ 0x01 });

    ASSERT_TRUE(WaitUntil([&]() { return bus.ReceivedFrameCount() >= 1; }, std::chrono::seconds(10)));
    EXPECT_TRUE(bus.SawLawicelChannelOpen())
        << "the Lawicel setup sequence never opened the channel; raw stream was: " << bus.RawHostBytes();

    port.SetListener(nullptr);
    port.DeInitInternal();
}

/* --- The CAN entry handler on top of the live transport --- */

namespace
{
class CanEntryHandlerFixture
{
public:
    CanEntryHandlerFixture() : bus(CanWire::Stm32), server(bus)
    {
        port.SetDeviceType(CanDeviceType::STM32);
        port.SetTcp(true);
        port.SetTcpIp("127.0.0.1");
        port.SetTcpPort(server.Port());
        port.SetEnabled(true);
        port.Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(port);
    }

    ~CanEntryHandlerFixture()
    {
        handler.reset();
        supervisor.reset();
        port.DeInitInternal();
    }

    // !\brief Builds the handler once the transmit list is seeded.
    void StartHandler()
    {
        handler = std::make_unique<CanEntryHandler>(entry_loader, rx_loader, mapping_loader, port, clock);
        handler->Init();
    }

    // !\brief Arms the periodic entries, which the GUI does with its send checkbox.
    void EnablePeriodicSending()
    {
        handler->WithModel([](CanEntryHandler::Model& model)
        {
            for(auto& entry : model.tx_entries)
                entry->send = true;
        });
    }

    [[nodiscard]] bool WaitForLink()
    {
        return WaitUntil([this]() { return server.IsConnected() && port.IsOpen(); });
    }

    CanBusSimulator bus;
    TcpWireServer server;
    CanSerialPort port;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
    InMemoryCanEntryLoader entry_loader;
    InMemoryCanRxEntryLoader rx_loader;
    InMemoryCanMappingLoader mapping_loader;
    SystemClock clock;
    std::unique_ptr<CanEntryHandler> handler;
};
}

TEST(CanEntryHandlerE2ETest, APeriodicEntryKeepsPuttingFramesOnTheBus)
{
    CanEntryHandlerFixture fixture;
    ASSERT_TRUE(fixture.WaitForLink());
    fixture.entry_loader.Add(0x101, { 0x0A, 0x0B }, 10);
    fixture.StartHandler();
    fixture.EnablePeriodicSending();

    ASSERT_TRUE(WaitUntil([&]() { return fixture.bus.ReceivedFrameCount() >= 3; }, std::chrono::seconds(10)))
        << "the periodic entry produced only " << fixture.bus.ReceivedFrameCount() << " frames";

    const auto frames = fixture.bus.ReceivedFrames();
    EXPECT_EQ(frames[0].id, 0x101u);
    EXPECT_EQ(frames[0].data, (std::vector<std::uint8_t>{ 0x0A, 0x0B }));
    EXPECT_GE(fixture.handler->GetTxFrameCount(), 3u);
}

TEST(CanEntryHandlerE2ETest, ReceivedFramesAreTrackedWithTheirPeriodAndCount)
{
    CanEntryHandlerFixture fixture;
    ASSERT_TRUE(fixture.WaitForLink());
    fixture.StartHandler();

    for(int index = 0; index < 3; ++index)
    {
        fixture.bus.InjectFrame(0x2AA, std::vector<std::uint8_t>{ static_cast<std::uint8_t>(index) });
        std::this_thread::sleep_for(20ms);
    }

    ASSERT_TRUE(WaitUntil([&]() { return fixture.handler->GetRxFrameCount() >= 3; }))
        << "only " << fixture.handler->GetRxFrameCount() << " frames were seen";

    /* Nothing here may keep a pointer past the visitor: the receive thread
       owns these entries and rehashes the map. */
    std::vector<std::uint8_t> data;
    std::size_t count = 0;
    const bool found = fixture.handler->WithModel([&](CanEntryHandler::Model& model)
    {
        const auto entry = model.rx_data.find(0x2AA);
        if(entry == model.rx_data.end() || !entry->second)
            return false;
        data = entry->second->data;
        count = entry->second->count;
        return true;
    });

    ASSERT_TRUE(found);
    EXPECT_EQ(data, (std::vector<std::uint8_t>{ 0x02 }));
    EXPECT_GE(count, 1u);
}

TEST(CanEntryHandlerE2ETest, InsertingADefaultEntryPicksAFreeFrameId)
{
    CanEntryHandlerFixture fixture;
    fixture.entry_loader.Add(CanEntryHandler::kNewTxEntryDefaultId, { 0xAA }, 0);
    fixture.entry_loader.Add(CanEntryHandler::kNewTxEntryDefaultId + 1, { 0xBB }, 0);
    fixture.StartHandler();

    /* The search and the insert are one critical section in the handler; the
       sender page used to run the search in a button handler. */
    const uint32_t chosen = fixture.handler->InsertDefaultTxEntryAfter(1);
    EXPECT_EQ(chosen, CanEntryHandler::kNewTxEntryDefaultId + 2);

    fixture.handler->WithModel([&](CanEntryHandler::Model& model)
    {
        ASSERT_EQ(model.tx_entries.size(), 3u);
        EXPECT_EQ(model.tx_entries[1]->id, chosen) << "inserted after the first row";
    });
}

TEST(CanEntryHandlerE2ETest, DuplicateRemoveAndReorderKeepTheListConsistent)
{
    CanEntryHandlerFixture fixture;
    fixture.entry_loader.Add(0x100, { 0x01 }, 0);
    fixture.entry_loader.Add(0x200, { 0x02 }, 0);
    fixture.entry_loader.Add(0x300, { 0x03 }, 0);
    fixture.StartHandler();

    EXPECT_TRUE(fixture.handler->DuplicateFirstTxEntry(0x200));
    EXPECT_FALSE(fixture.handler->DuplicateFirstTxEntry(0x999));

    const auto swapped_to = fixture.handler->SwapTxEntriesById(0x100, 0x300);
    ASSERT_TRUE(swapped_to.has_value());
    EXPECT_EQ(*swapped_to, 2u) << "the moved entry lands where 0x300 was";

    fixture.handler->RotateTxFrontToBack();
    fixture.handler->RemoveTxEntries(0x200);

    fixture.handler->WithModel([](CanEntryHandler::Model& model)
    {
        /* Duplicate assigns id + 1 and disarms the copy, so:
           100 200 300 -> dup(200): 100 200 300 201 ->
           swap(100,300): 300 200 100 201 -> rotate front: 200 100 201 300 ->
           remove(200): 100 201 300. */
        ASSERT_EQ(model.tx_entries.size(), 3u);
        EXPECT_EQ(model.tx_entries[0]->id, 0x100u);
        EXPECT_EQ(model.tx_entries[1]->id, 0x201u);
        EXPECT_EQ(model.tx_entries[2]->id, 0x300u);
    });
}


TEST(CanEntryHandlerE2ETest, RecordingCapturesBothDirectionsOfTheTraffic)
{
    CanEntryHandlerFixture fixture;
    ASSERT_TRUE(fixture.WaitForLink());
    fixture.entry_loader.Add(0x111, { 0x01 }, 0);
    fixture.StartHandler();
    fixture.handler->StartRecording();

    fixture.handler->SendDataFrame(0x111, std::vector<std::uint8_t>{ 0x01 });
    fixture.bus.InjectFrame(0x222, std::vector<std::uint8_t>{ 0x02 });

    ASSERT_TRUE(WaitUntil([&]()
    {
        return fixture.handler->WithModel([](CanEntryHandler::Model& model)
            { return model.log.Entries().size() >= 2; });
    })) << "the recording did not capture both directions";

    bool saw_tx = false;
    bool saw_rx = false;
    fixture.handler->WithModel([&](CanEntryHandler::Model& model)
    {
        for(const auto& entry : model.log.Entries())
        {
            saw_tx = saw_tx || (entry->direction == CAN_LOG_DIR_TX && entry->frame_id == 0x111u);
            saw_rx = saw_rx || (entry->direction == CAN_LOG_DIR_RX && entry->frame_id == 0x222u);
        }
    });
    EXPECT_TRUE(saw_tx);
    EXPECT_TRUE(saw_rx);
}

TEST(CanEntryHandlerE2ETest, ARecordingIsWrittenAsCsvWithARowPerFrame)
{
    /* The CSV export and the per-frame log view render the same five fields
       from the same entry, so this pins the written form. Nothing covered it
       while both were spelled out separately. */
    CanEntryHandlerFixture fixture;
    ASSERT_TRUE(fixture.WaitForLink());
    fixture.entry_loader.Add(0x111, { 0xAB }, 0);
    fixture.StartHandler();
    fixture.handler->StartRecording();

    fixture.handler->SendDataFrame(0x111, std::vector<std::uint8_t>{ 0xAB });
    fixture.bus.InjectFrame(0x222, std::vector<std::uint8_t>{ 0xCD, 0xEF });

    ASSERT_TRUE(WaitUntil([&]()
    {
        return fixture.handler->WithModel([](CanEntryHandler::Model& model)
            { return model.log.Entries().size() >= 2; });
    })) << "the recording did not capture both directions";

    const e2e::ScopedTempDirectory temp("windowshelper-can-e2e-");
    std::filesystem::path path = temp.File("recording.csv");
    ASSERT_TRUE(fixture.handler->SaveRecordingToFile(path));

    std::ifstream file(path);
    ASSERT_TRUE(file.is_open());
    std::vector<std::string> lines;
    for(std::string line; std::getline(file, line); )
    {
        if(!line.empty() && line.back() == '\r')
            line.pop_back();
        if(!line.empty())
            lines.push_back(line);
    }

    ASSERT_GE(lines.size(), 3u) << "a header and a row per captured frame";
    EXPECT_EQ(lines.front(), "Time,Direction,FrameID,DataSize,Data,Comment");

    const bool tx_row = std::ranges::any_of(lines, [](const std::string& line)
        { return line.contains(",TX,111,1,AB"); });
    /* The payload column is space-separated inside its comma-separated
       field - which only a multi-byte frame shows. */
    const bool rx_row = std::ranges::any_of(lines, [](const std::string& line)
        { return line.contains(",RX,222,2,CD EF"); });
    std::string written;
    for(const std::string& line : lines)
        written += "\n  " + line;

    EXPECT_TRUE(tx_row) << "no transmitted frame in:" << written;
    EXPECT_TRUE(rx_row) << "no received frame in:" << written;
}

TEST(CanEntryHandlerE2ETest, SavingAnEmptyRecordingWritesNothingAndSaysSo)
{
    CanEntryHandlerFixture fixture;
    ASSERT_TRUE(fixture.WaitForLink());
    fixture.StartHandler();

    const e2e::ScopedTempDirectory temp("windowshelper-can-e2e-");
    std::filesystem::path path = temp.File("empty.csv");
    EXPECT_FALSE(fixture.handler->SaveRecordingToFile(path));
    EXPECT_FALSE(std::filesystem::exists(path)) << "an empty recording must not leave a file behind";
}
