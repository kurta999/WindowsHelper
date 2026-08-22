// End-to-end tests for the Modbus polling layer.
//
// ModbusE2ETests covers the transport: one request, one response, one function
// code at a time. This file covers the layer above it, where the policy lives.
// The real ModbusEntryHandler runs its own worker thread, drives the real
// ModbusMasterSerialPort over a loopback socket into a simulated slave, and the
// assertions look at the register model the GUI would render plus the bytes the
// device actually saw.
//
// Nothing between the handler and the wire is stubbed. What is supplied from
// the test is the configuration (normally XML or JSON on disk) and the two
// collaborators the application injects: the event sink and the panel helper.

#include "support/E2ESupport.hpp"
#include "support/ModbusSlaveSimulator.hpp"
#include "support/ModbusTestLoaders.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <set>
#include <sstream>

using namespace e2e;

namespace
{
constexpr std::uint8_t SLAVE_ID = 0x21;

// The handler retries in its own loop, so the per-request budget can be short.
constexpr std::uint16_t RESPONSE_TIMEOUT_MS = 400;
constexpr std::uint16_t POLLING_RATE_MS = 20;

// Polling plus the worker's 200 ms settle before it opens the port.
constexpr auto POLL_TIMEOUT = std::chrono::seconds(10);

/* --- Request decoding, so assertions can talk about addresses instead of bytes --- */

constexpr std::size_t MBAP_SIZE = 6;

struct DecodedRequest
{
    std::uint8_t function_code{};
    std::uint16_t address{};
    std::uint16_t count{};
    std::vector<std::uint8_t> payload;  /* everything after address + count */

    bool operator<(const DecodedRequest& other) const
    {
        return std::tie(function_code, address, count, payload) <
            std::tie(other.function_code, other.address, other.count, other.payload);
    }
    bool operator==(const DecodedRequest& other) const = default;
};

[[nodiscard]] std::uint16_t BigEndian(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
}

// !\brief Turns one MBAP framed request into function code, address and count.
[[nodiscard]] std::optional<DecodedRequest> Decode(const std::vector<std::uint8_t>& request)
{
    if(request.size() < MBAP_SIZE + 6)
        return std::nullopt;

    DecodedRequest decoded;
    decoded.function_code = request[MBAP_SIZE + 1];
    decoded.address = BigEndian(request, MBAP_SIZE + 2);
    decoded.count = BigEndian(request, MBAP_SIZE + 4);
    decoded.payload.assign(request.begin() + MBAP_SIZE + 6, request.end());
    return decoded;
}

// !\brief Every distinct request the device saw for one function code.
[[nodiscard]] std::set<DecodedRequest> DistinctRequests(const ModbusSlaveSimulator& slave,
    std::uint8_t function_code)
{
    std::set<DecodedRequest> result;
    for(const auto& raw : slave.Requests())
    {
        const auto decoded = Decode(raw);
        if(decoded && decoded->function_code == function_code)
            result.insert(*decoded);
    }
    return result;
}

[[nodiscard]] std::size_t CountRequests(const ModbusSlaveSimulator& slave, std::uint8_t function_code)
{
    std::size_t count = 0;
    for(const auto& raw : slave.Requests())
    {
        const auto decoded = Decode(raw);
        if(decoded && decoded->function_code == function_code)
            ++count;
    }
    return count;
}

/* --- Configuration shorthand --- */

[[nodiscard]] ModbusItemSeed Reg(std::string name, std::size_t offset,
    ModbusBitfieldType type = MBT_UI16)
{
    ModbusItemSeed seed;
    seed.name = std::move(name);
    seed.offset = offset;
    seed.type = type;
    return seed;
}

class ScopedTempDirectory
{
public:
    ScopedTempDirectory() :
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-modbus-e2e-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    [[nodiscard]] std::filesystem::path File(const std::string& name) const { return m_path / name; }

private:
    std::filesystem::path m_path;
};

// !\brief Owns a live ModbusEntryHandler talking to a simulated slave over loopback.
class ModbusEntryHandlerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        slave = std::make_unique<ModbusSlaveSimulator>(ModbusWire::Tcp, SLAVE_ID);
        server = std::make_unique<TcpWireServer>(*slave);
        loader.devices["device-a"].slave_id = SLAVE_ID;
    }

    void TearDown() override
    {
        if(handler)
            handler->Shutdown();
        handler.reset();
        server.reset();
        slave.reset();
    }

    // !\brief The seed the default device is built from; fill it before Start().
    ModbusDeviceSeed& Device(const std::string& name = "device-a")
    {
        auto& device = loader.devices[name];
        device.slave_id = SLAVE_ID;
        return device;
    }

    // !\brief Builds the handler, points it at the loopback slave and starts polling.
    void Start(std::uint16_t response_timeout_ms = RESPONSE_TIMEOUT_MS)
    {
        handler = std::make_unique<ModbusEntryHandler>(loader, &sink);
        handler->SetDefaultConfigName("in-memory");
        handler->SetReady(true);
        handler->SetPollingRate(POLLING_RATE_MS);
        handler->SetValueObserver(&helper);
        handler->Init();

        auto& serial = handler->GetSerial();
        serial.SetTcp(true);
        serial.SetTcpIp("127.0.0.1");
        serial.SetTcpPort(server->Port());
        serial.SetEnabled(true);
        serial.m_ResponseTimeout = response_timeout_ms;

        handler->Start();
    }

    [[nodiscard]] bool WaitForLink()
    {
        return WaitUntil([this]() { return server->IsConnected() && handler->GetSerial().IsOpen(); },
            POLL_TIMEOUT);
    }

    // !\brief Waits until at least one full polling round has been answered.
    [[nodiscard]] bool WaitForPoll(std::uint8_t function_code, std::size_t at_least = 1)
    {
        return WaitUntil([&]() { return CountRequests(*slave, function_code) >= at_least; },
            POLL_TIMEOUT);
    }

    /* These reached into the handler's private tables behind its private
       mutex. WithTable is the accessor the GUI has to use for exactly the same
       reason - the polling worker writes these items - so the tests use it too
       rather than a second way in. */
    template <typename F>
    [[nodiscard]] decltype(auto) WithTable(ModbusEntryHandler::Table table, F&& fn)
    {
        return handler->WithTable(table, std::forward<F>(fn));
    }

    [[nodiscard]] std::uint64_t HoldingValue(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Holding,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Integer(); });
    }

    [[nodiscard]] float HoldingFloat(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Holding,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Float(); });
    }

    [[nodiscard]] double HoldingDouble(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Holding,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Double(); });
    }

    [[nodiscard]] std::uint64_t CoilValue(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Coils,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Integer(); });
    }

    [[nodiscard]] std::uint64_t InputValue(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Input,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Integer(); });
    }

    [[nodiscard]] std::uint64_t InputStatusValue(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::InputStatus,
            [index](const ModbusItemType& items) { return items.at(index)->m_Value.Integer(); });
    }

    [[nodiscard]] std::size_t HoldingCount()
    {
        return handler->ItemCount(ModbusEntryHandler::Table::Holding);
    }

    [[nodiscard]] std::string HoldingName(std::size_t index)
    {
        return WithTable(ModbusEntryHandler::Table::Holding,
            [index](const ModbusItemType& items) { return items.at(index)->m_Name; });
    }

    std::unique_ptr<ModbusSlaveSimulator> slave;
    std::unique_ptr<TcpWireServer> server;
    std::unique_ptr<ModbusEntryHandler> handler;
    InMemoryModbusEntryLoader loader;
    RecordingModbusEventSink sink;
    RecordingModbusHelper helper;
};
}

/* --- Polling --- */

TEST_F(ModbusEntryHandlerTest, PollingFillsEveryTableFromTheDevice)
{
    Device().coils = { Reg("run", 0, MBT_BOOL), Reg("stop", 1, MBT_BOOL) };
    Device().input_status = { Reg("ready", 0, MBT_BOOL) };
    Device().holding = { Reg("setpoint", 0), Reg("mode", 1) };
    Device().input = { Reg("actual", 0) };

    slave->SetCoil(0, true);
    slave->SetCoil(1, false);
    slave->SetDiscreteInput(0, true);
    slave->SetHoldingRegister(0, 0x1234);
    slave->SetHoldingRegister(1, 0x00FF);
    slave->SetInputRegister(0, 0xBEEF);

    Start();
    ASSERT_TRUE(WaitForLink());

    // The worker polls coils, discrete inputs, holding and input registers in
    // that order, so the last table is what tells us a full round finished.
    ASSERT_TRUE(WaitUntil([this]()
    {
        return InputValue(0) == 0xBEEFu;
    }, POLL_TIMEOUT)) << "a full polling round never completed";

    EXPECT_EQ(HoldingValue(0), 0x1234u);
    EXPECT_EQ(HoldingValue(1), 0x00FFu);
    EXPECT_EQ(CoilValue(0), 1u);
    EXPECT_EQ(CoilValue(1), 0u);
    {
        EXPECT_EQ(InputStatusValue(0), 1u);
    }
}

TEST_F(ModbusEntryHandlerTest, PollingDecodesEveryRegisterWidthTheConfigurationDeclares)
{
    // Offsets are laid out so each item owns exactly the registers its type needs.
    Device().holding = {
        Reg("u16", 0, MBT_UI16),
        Reg("i16", 1, MBT_I16),
        Reg("u32", 2, MBT_UI32),
        Reg("float", 4, MBT_FLOAT),
        Reg("u64", 6, MBT_UI64),
        Reg("double", 10, MBT_DOUBLE),
    };

    slave->SetHoldingRegister(0, 0x0102);
    slave->SetHoldingRegister(1, 0xFFFE);              /* -2 as int16 */
    slave->SetHoldingRegister(2, 0xCDEF);
    slave->SetHoldingRegister(3, 0xAB89);              /* 0xAB89CDEF, low word first */
    slave->SetHoldingRegister(4, 0x0000);
    slave->SetHoldingRegister(5, 0x4248);              /* 50.0f */
    for(std::uint16_t index = 0; index < 4; ++index)
        slave->SetHoldingRegister(static_cast<std::uint16_t>(6 + index),
            static_cast<std::uint16_t>(0x1111 * (index + 1)));
    slave->SetHoldingRegister(10, 0x0000);
    slave->SetHoldingRegister(11, 0x0000);
    slave->SetHoldingRegister(12, 0x0000);
    slave->SetHoldingRegister(13, 0x4059);             /* 100.0 as IEEE754 double */

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0102u; }, POLL_TIMEOUT));
    ASSERT_TRUE(WaitUntil([this]() { return HoldingDouble(5) == 100.0; }, POLL_TIMEOUT))
        << "the last item in the block never arrived";

    EXPECT_EQ(static_cast<std::int16_t>(HoldingValue(1) & 0xFFFF), -2);
    EXPECT_EQ(HoldingValue(2), 0xAB89CDEFu);
    EXPECT_FLOAT_EQ(HoldingFloat(3), 50.0f);
    EXPECT_EQ(HoldingValue(4), 0x4444333322221111ull);
    EXPECT_DOUBLE_EQ(HoldingDouble(5), 100.0);
}

TEST_F(ModbusEntryHandlerTest, AdjacentRegistersArePolledAsOneBlockAndAGapSplitsThem)
{
    Device().holding = { Reg("a", 0), Reg("b", 1), Reg("c", 2), Reg("far", 40) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03, 2));

    const auto requests = DistinctRequests(*slave, 0x03);
    ASSERT_EQ(requests.size(), 2u) << "the three adjacent registers should share one request";
    auto it = requests.begin();
    EXPECT_EQ(it->address, 0u);
    EXPECT_EQ(it->count, 3u);
    ++it;
    EXPECT_EQ(it->address, 40u);
    EXPECT_EQ(it->count, 1u);
}

TEST_F(ModbusEntryHandlerTest, TheConfiguredTableOffsetIsAddedToEveryPolledAddress)
{
    Device().holding = { Reg("first", 0), Reg("second", 1) };
    Device().input = { Reg("measurement", 0) };
    Device().coils = { Reg("relay", 0, MBT_BOOL) };
    Device().entries.holdingOffset = 0x1000;
    Device().entries.inputOffset = 0x2000;
    Device().entries.coilsOffset = 0x3000;

    slave->SetHoldingRegister(0x1000, 0x0055);
    slave->SetInputRegister(0x2000, 0x0077);
    slave->SetCoil(0x3000, true);

    Start();
    ASSERT_TRUE(WaitForLink());

    // Input registers are the last table of a polling round, so waiting for
    // that one is what guarantees all three requests have been issued.
    ASSERT_TRUE(WaitUntil([this]()
    {
        return InputValue(0) == 0x0077u;
    }, POLL_TIMEOUT)) << "a full polling round never completed";
    EXPECT_EQ(HoldingValue(0), 0x0055u) << "the holding base offset was not applied";

    const auto holding = DistinctRequests(*slave, 0x03);
    ASSERT_FALSE(holding.empty());
    EXPECT_EQ(holding.begin()->address, 0x1000u);

    const auto input = DistinctRequests(*slave, 0x04);
    ASSERT_FALSE(input.empty());
    EXPECT_EQ(input.begin()->address, 0x2000u);

    const auto coils = DistinctRequests(*slave, 0x01);
    ASSERT_FALSE(coils.empty());
    EXPECT_EQ(coils.begin()->address, 0x3000u);
}

TEST_F(ModbusEntryHandlerTest, OnlyItemsBelongingToTheSelectedBranchArePolled)
{
    // Branch ids are a bitmask; "branch_1" is 2 and the handler defaults to
    // "default", which is 1. An item that belongs to neither must be skipped.
    Device().holding = { Reg("shared", 0), Reg("other branch", 10) };
    Device().holding[0].branches = 1;
    Device().holding[1].branches = 2;

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03, 3));

    const auto requests = DistinctRequests(*slave, 0x03);
    ASSERT_EQ(requests.size(), 1u) << "an item outside the active branch was still polled";
    EXPECT_EQ(requests.begin()->address, 0u);
}

TEST_F(ModbusEntryHandlerTest, ChangedRowsAreQueuedToThePanelHelper)
{
    Device().holding = { Reg("a", 0), Reg("b", 1) };
    slave->SetHoldingRegister(0, 0x0001);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 1u; }, POLL_TIMEOUT));

    EXPECT_TRUE(helper.ChangedRows(IModbusValueObserver::Table::Holding).contains(0));

    // A value that does not move must not keep waking the GUI up.
    helper.Clear();
    ASSERT_TRUE(WaitForPoll(0x03, CountRequests(*slave, 0x03) + 3));
    EXPECT_TRUE(helper.ChangedRows(IModbusValueObserver::Table::Holding).empty())
        << "an unchanged register was reported as changed";

    slave->SetHoldingRegister(1, 0x00AB);
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(1) == 0xABu; }, POLL_TIMEOUT));
    EXPECT_TRUE(helper.ChangedRows(IModbusValueObserver::Table::Holding).contains(1));
}

/* --- Writes --- */

TEST_F(ModbusEntryHandlerTest, EditCoilIsFlushedToTheDeviceAndPolledBack)
{
    Device().coils = { Reg("relay", 7, MBT_BOOL) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x01));

    handler->EditCoil(0, true);

    ASSERT_TRUE(WaitUntil([this]() { return slave->GetCoil(7); }, POLL_TIMEOUT))
        << "the coil write never reached the device";
    ASSERT_TRUE(WaitUntil([this]() { return CoilValue(0) == 1u; }, POLL_TIMEOUT))
        << "the written coil was not polled back";

    handler->EditCoil(0, false);
    ASSERT_TRUE(WaitUntil([this]() { return !slave->GetCoil(7); }, POLL_TIMEOUT));
}

TEST_F(ModbusEntryHandlerTest, EditHoldingWritesOneRegisterAndPollsItBack)
{
    Device().holding = { Reg("setpoint", 4) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->EditHolding(0, 0x4321);

    ASSERT_TRUE(WaitUntil([this]() { return slave->GetHoldingRegister(4) == 0x4321; }, POLL_TIMEOUT))
        << "the register write never reached the device";
    EXPECT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x4321u; }, POLL_TIMEOUT));
}

TEST_F(ModbusEntryHandlerTest, EditHoldingOnAWideItemWritesEveryRegisterItSpans)
{
    Device().holding = { Reg("counter", 0, MBT_UI32) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->EditHolding(0, 0xDEADBEEF);

    ASSERT_TRUE(WaitUntil([this]()
    {
        return slave->GetHoldingRegister(0) == 0xBEEF && slave->GetHoldingRegister(1) == 0xDEAD;
    }, POLL_TIMEOUT)) << "a 32 bit item must be written as two registers, low word first";

    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0xDEADBEEFu; }, POLL_TIMEOUT));

    const auto writes = DistinctRequests(*slave, 0x10);
    ASSERT_FALSE(writes.empty());
    EXPECT_EQ(writes.begin()->address, 0u);
    EXPECT_EQ(writes.begin()->count, 2u);
}

TEST_F(ModbusEntryHandlerTest, EditHoldingFloatAndDoubleRoundTripThroughTheDevice)
{
    Device().holding = { Reg("temperature", 0, MBT_FLOAT), Reg("energy", 2, MBT_DOUBLE) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->EditHoldingFloat(0, -12.5f);
    handler->EditHoldingDouble(1, 1234.5);

    ASSERT_TRUE(WaitUntil([this]() { return HoldingFloat(0) == -12.5f; }, POLL_TIMEOUT))
        << "the float never made it to the device and back";
    ASSERT_TRUE(WaitUntil([this]() { return HoldingDouble(1) == 1234.5; }, POLL_TIMEOUT))
        << "the double never made it to the device and back";
}

TEST_F(ModbusEntryHandlerTest, AWriteWhoseAddressWouldOverflowIsCountedAsAnErrorAndNotSent)
{
    // 0xFFFF is a valid register address, but adding the table base pushes it
    // past the 16 bit address space, so the request must not go out.
    Device().holding = { Reg("top", 0xFFFF) };
    Device().entries.holdingOffset = 0x10;

    Start();
    ASSERT_TRUE(WaitForLink());

    // The same overflow check skips the read, so this configuration never puts
    // a poll on the wire at all - the write is the only traffic it could cause.
    std::this_thread::sleep_for(100ms);
    const std::size_t writes_before = CountRequests(*slave, 0x10) + CountRequests(*slave, 0x06);
    const std::size_t errors_before = handler->GetErrFrameCount();
    handler->EditHolding(0, 0x1111);

    ASSERT_TRUE(WaitUntil([&]() { return handler->GetErrFrameCount() > errors_before; }, POLL_TIMEOUT))
        << "the rejected write was not counted as an error";
    EXPECT_EQ(CountRequests(*slave, 0x10) + CountRequests(*slave, 0x06), writes_before)
        << "an out of range write still reached the wire";
}

/* --- Bitfields, end to end --- */

TEST_F(ModbusEntryHandlerTest, BitfieldsAreDecodedFromThePolledRegisterAndWrittenBackToIt)
{
    // Two nibbles inside one holding register. Bit offset 0 is the most
    // significant bit of the first byte of the value, which is how
    // libs/bitfield addresses a buffer.
    ModbusItemSeed status = Reg("status", 0);
    status.mapping = {
        ModbusMappingSeed{ 0, 4, MBT_UI8, "mode" },
        ModbusMappingSeed{ 4, 4, MBT_UI8, "level" },
    };
    Device().holding = { status };

    slave->SetHoldingRegister(0, 0x1234);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x1234u; }, POLL_TIMEOUT));

    const auto fields = handler->GetMapForHolding(0, true);
    ASSERT_EQ(fields.size(), 2u);
    EXPECT_EQ(std::get<1>(fields[0]), "3") << "the high nibble of the low byte of 0x1234";
    EXPECT_EQ(std::get<1>(fields[1]), "4");
    EXPECT_EQ(std::get<2>(fields[0])->m_Name, "mode");
    EXPECT_EQ(std::get<2>(fields[1])->m_Name, "level");

    // Editing only touches the mapped bits; the rest of the register survives.
    handler->ApplyEditingOnHolding(0, { "5", "6" });

    ASSERT_TRUE(WaitUntil([this]() { return slave->GetHoldingRegister(0) == 0x1256; }, POLL_TIMEOUT))
        << "the edited bitfields did not reach the device as 0x1256, got "
        << std::hex << slave->GetHoldingRegister(0);
}

/* --- Counters --- */

TEST_F(ModbusEntryHandlerTest, TheFrameCountersFollowSuccessfulAndFailedReads)
{
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return handler->GetRxFrameCount() >= 3; }, POLL_TIMEOUT));

    EXPECT_GE(handler->GetTxFrameCount(), handler->GetRxFrameCount());
    EXPECT_EQ(handler->GetErrFrameCount(), 0u);

    slave->InjectException(0x03, ModbusExceptionCode::IllegalDataAddress);
    EXPECT_TRUE(WaitUntil([this]() { return handler->GetErrFrameCount() >= 1; }, POLL_TIMEOUT))
        << "an exception response was not counted as a failed read";
}

/* --- Supervision --- */

TEST_F(ModbusEntryHandlerTest, ASilentDeviceCostsTheConnectionAndTheHandlerReconnects)
{
    Device().holding = { Reg("value", 0) };
    slave->SetHoldingRegister(0, 0x0042);

    Start(/*response_timeout_ms=*/60);
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    // The worker gives up on the link after MAX_INLINE_TIMEOUT_PACKETS
    // unanswered requests. Twenty silent answers is comfortably past that.
    slave->DropNextResponses(20);

    ASSERT_TRUE(WaitUntil([this]() { return server->AcceptedConnections() >= 2; },
        std::chrono::seconds(30))) << "the handler never dropped and reopened the dead link";

    handler->ClearValues();
    EXPECT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0042u; }, POLL_TIMEOUT))
        << "polling did not resume after the reconnect";
}

TEST_F(ModbusEntryHandlerTest, PausingPollingClosesTheLinkAndResumingReopensIt)
{
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->SetPollingStatus(false);
    ASSERT_TRUE(WaitUntil([this]() { return !server->IsConnected(); }, POLL_TIMEOUT))
        << "pausing left the socket open";

    const std::size_t requests_while_paused = slave->RequestCount();
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(slave->RequestCount(), requests_while_paused) << "a paused handler kept polling";

    handler->SetPollingStatus(true);
    EXPECT_TRUE(WaitUntil([&]() { return slave->RequestCount() > requests_while_paused; },
        POLL_TIMEOUT)) << "resuming did not reopen the link";
}

TEST_F(ModbusEntryHandlerTest, DisablingTheHandlerStopsTheTrafficAndEnablingResumesIt)
{
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->SetEnabled(false);
    EXPECT_FALSE(handler->IsEnabled());
    ASSERT_TRUE(WaitUntil([this]() { return !server->IsConnected(); }, POLL_TIMEOUT));

    const std::size_t requests_while_disabled = slave->RequestCount();
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(slave->RequestCount(), requests_while_disabled);

    handler->SetEnabled(true);
    EXPECT_TRUE(handler->IsEnabled());
    EXPECT_TRUE(WaitUntil([&]() { return slave->RequestCount() > requests_while_disabled; },
        POLL_TIMEOUT)) << "the handler never resumed after being re-enabled";
}

/* --- Recording --- */

TEST_F(ModbusEntryHandlerTest, RecordingCapturesBothDirectionsAndWritesThemToACsv)
{
    ScopedTempDirectory temp;
    Device().holding = { Reg("value", 0) };
    slave->SetHoldingRegister(0, 0x00AA);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    handler->ToggleRecording(true, false);
    ASSERT_TRUE(WaitUntil([this]()
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        return handler->FrameLog().Frames().size() >= 4;
    }, POLL_TIMEOUT)) << "nothing was recorded while recording was on";

    handler->ToggleRecording(false, true);  /* pause: keeps what was captured */

    auto path = temp.File("modbus-recording.csv");
    ASSERT_TRUE(handler->SaveRecordingToFile(path));
    EXPECT_EQ(sink.SavedCount(), 1) << "the event sink was not told about the saved recording";
    EXPECT_EQ(sink.LastPath(), path);
    EXPECT_GT(sink.LastDurationNs(), 0);

    std::ifstream file(path);
    ASSERT_TRUE(file.is_open());
    std::string header;
    ASSERT_TRUE(static_cast<bool>(std::getline(file, header)));
    EXPECT_EQ(header, "Time,Direction,FunctionCode,DataSize,Data");

    bool saw_tx = false;
    bool saw_rx = false;
    std::string line;
    while(std::getline(file, line))
    {
        std::istringstream fields(line);
        std::string time;
        std::string direction;
        std::string function_code;
        std::getline(fields, time, ',');
        std::getline(fields, direction, ',');
        std::getline(fields, function_code, ',');
        saw_tx = saw_tx || direction == "TX";
        saw_rx = saw_rx || direction == "RX";
        EXPECT_EQ(function_code, "3") << "an unexpected function code turned up in the recording";
    }
    EXPECT_TRUE(saw_tx) << "no transmitted frame was recorded";
    EXPECT_TRUE(saw_rx) << "no received frame was recorded";
}

TEST_F(ModbusEntryHandlerTest, SavingAnEmptyRecordingFailsAndRaisesNoEvent)
{
    ScopedTempDirectory temp;
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());

    auto path = temp.File("empty.csv");
    EXPECT_FALSE(handler->SaveRecordingToFile(path));
    EXPECT_EQ(sink.SavedCount(), 0);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(ModbusEntryHandlerTest, StoppingRecordingClearsTheLogWhilePausingKeepsIt)
{
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());
    handler->ToggleRecording(true, false);
    ASSERT_TRUE(WaitUntil([this]()
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        return handler->FrameLog().Frames().size() >= 4;
    }, POLL_TIMEOUT));

    handler->ToggleRecording(false, true);
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        EXPECT_FALSE(handler->FrameLog().Frames().empty()) << "a pause must not throw the log away";
    }

    handler->ToggleRecording(false, false);
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        EXPECT_TRUE(handler->FrameLog().Frames().empty()) << "stopping should clear the log";
    }
    EXPECT_EQ(handler->GetTxFrameCount(), 0u);
    EXPECT_EQ(handler->GetRxFrameCount(), 0u);
    EXPECT_EQ(handler->GetErrFrameCount(), 0u);
}

TEST_F(ModbusEntryHandlerTest, TheRecordingIsDroppedOnceItReachesItsEntryLimit)
{
    Device().holding = { Reg("value", 0) };

    Start();
    ASSERT_TRUE(WaitForLink());
    handler->SetMaxRecordedEntries(6);
    handler->ToggleRecording(true, false);

    // The limit is checked before each transmitted frame, so the log is emptied
    // rather than growing without bound.
    ASSERT_TRUE(WaitUntil([this]()
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        return handler->FrameLog().Frames().size() >= 4;
    }, POLL_TIMEOUT));

    for(int round = 0; round < 20; ++round)
    {
        std::scoped_lock lock(handler->FrameLog().Mutex());
        ASSERT_LE(handler->FrameLog().Frames().size(), 7u) << "the recording grew past its limit";
        std::this_thread::sleep_for(20ms);
    }
}

/* --- Multi-device configurations --- */

TEST_F(ModbusEntryHandlerTest, ChangingDeviceReplacesTheRegisterModelAndKeepsPolling)
{
    Device("device-a").holding = { Reg("a-value", 0) };
    Device("device-b").holding = { Reg("b-value", 50), Reg("b-other", 51) };
    loader.devices["device-b"].slave_id = SLAVE_ID;

    slave->SetHoldingRegister(0, 0x0011);
    slave->SetHoldingRegister(50, 0x0022);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0011u; }, POLL_TIMEOUT));

    EXPECT_EQ(handler->GetAvailableDevices(), (std::vector<std::string>{ "device-a", "device-b" }));
    EXPECT_EQ(handler->GetSelectedDevice(), "device-a");

    ASSERT_TRUE(handler->ChangeDevice("device-b"));
    EXPECT_EQ(handler->GetSelectedDevice(), "device-b");
    {
        ASSERT_EQ(HoldingCount(), 2u);
        EXPECT_EQ(HoldingName(0), "b-value");
    }

    EXPECT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0022u; }, POLL_TIMEOUT))
        << "polling did not restart against the new device";
    const auto requests = DistinctRequests(*slave, 0x03);
    EXPECT_TRUE(std::ranges::any_of(requests, [](const DecodedRequest& r) { return r.address == 50; }));
}

TEST_F(ModbusEntryHandlerTest, AFailedDeviceChangeLeavesTheOldConfigurationRunning)
{
    Device("device-a").holding = { Reg("a-value", 0) };
    slave->SetHoldingRegister(0, 0x0033);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0033u; }, POLL_TIMEOUT));

    EXPECT_FALSE(handler->ChangeDevice("no-such-device"));
    {
        ASSERT_EQ(HoldingCount(), 1u);
        EXPECT_EQ(HoldingName(0), "a-value");
    }

    handler->ClearValues();
    EXPECT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0x0033u; }, POLL_TIMEOUT))
        << "a rejected device change stopped the polling loop";
}

TEST_F(ModbusEntryHandlerTest, AFailedLoadDuringADeviceChangeKeepsTheOldModel)
{
    Device("device-a").holding = { Reg("a-value", 0) };
    Device("device-b").holding = { Reg("b-value", 50) };

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitForPoll(0x03));

    loader.fail_next_load = true;
    EXPECT_FALSE(handler->ChangeDevice("device-b"));
    {
        ASSERT_EQ(HoldingCount(), 1u);
        EXPECT_EQ(HoldingName(0), "a-value")
            << "a failed load must not leave the model half replaced";
    }
}

/* --- Value export and import --- */

TEST_F(ModbusEntryHandlerTest, ExportedValuesCanBeImportedBackAndAreWrittenToTheDevice)
{
    ScopedTempDirectory temp;
    Device().coils = { Reg("relay", 0, MBT_BOOL) };
    Device().holding = { Reg("setpoint", 0) };

    slave->SetCoil(0, true);
    slave->SetHoldingRegister(0, 0x0123);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]()
    {
        return HoldingValue(0) == 0x0123u && CoilValue(0) == 1u;
    }, POLL_TIMEOUT));

    auto path = temp.File("values.txt");
    handler->ExportValues(path);
    ASSERT_TRUE(std::filesystem::exists(path));

    {
        std::ifstream file(path);
        const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        EXPECT_NE(content.find("relay: true"), std::string::npos);
        EXPECT_NE(content.find("setpoint: 291"), std::string::npos) << "0x123 is 291";
    }

    // Move the device away from the exported state, then import it back. The
    // import queues writes, so the device has to end up where the file says.
    slave->SetCoil(0, false);
    slave->SetHoldingRegister(0, 0x0000);
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 0u && CoilValue(0) == 0u; }, POLL_TIMEOUT));

    handler->ImportValues(path);

    EXPECT_TRUE(WaitUntil([this]()
    {
        return slave->GetCoil(0) && slave->GetHoldingRegister(0) == 0x0123;
    }, POLL_TIMEOUT)) << "the imported values were not written back to the device";
    EXPECT_GE(helper.RefreshCount(), 1);
}

TEST_F(ModbusEntryHandlerTest, ImportingAMissingFileIsANoOp)
{
    Device().holding = { Reg("setpoint", 0) };
    slave->SetHoldingRegister(0, 0x0007);

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingValue(0) == 7u; }, POLL_TIMEOUT));

    handler->ImportValues("does-not-exist-anywhere.txt");

    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(HoldingValue(0), 7u);
    EXPECT_EQ(slave->GetHoldingRegister(0), 0x0007);
}

TEST_F(ModbusEntryHandlerTest, ClearingValuesZeroesTheModelWithoutTouchingTheDevice)
{
    Device().holding = { Reg("value", 0, MBT_FLOAT) };
    slave->SetHoldingRegister(0, 0x0000);
    slave->SetHoldingRegister(1, 0x4248);  /* 50.0f */

    Start();
    ASSERT_TRUE(WaitForLink());
    ASSERT_TRUE(WaitUntil([this]() { return HoldingFloat(0) == 50.0f; }, POLL_TIMEOUT));

    handler->SetPollingStatus(false);
    ASSERT_TRUE(WaitUntil([this]() { return !server->IsConnected(); }, POLL_TIMEOUT));

    handler->ClearValues();
    EXPECT_EQ(HoldingFloat(0), 0.0f);
    EXPECT_EQ(slave->GetHoldingRegister(1), 0x4248) << "clearing the display must not write to the device";
}

/* --- Persistence --- */

TEST_F(ModbusEntryHandlerTest, SavingAnXmlConfigurationGoesToTheLegacySideFile)
{
    Device().holding = { Reg("a", 0), Reg("b", 1) };

    Start();
    ASSERT_TRUE(WaitForLink());

    handler->SetDefaultConfigName("Modbus.xml");
    handler->Save();
    EXPECT_EQ(loader.save_count, 1);
    EXPECT_EQ(loader.last_saved_path, std::filesystem::path("Modbus2.xml"))
        << "an XML configuration is never overwritten in place";
    EXPECT_EQ(loader.last_saved_holding_count, 2u);

    handler->SetDefaultConfigName("devices.json");
    handler->Save();
    EXPECT_EQ(loader.last_saved_path, std::filesystem::path("devices.json"))
        << "a JSON configuration is saved in place";
}
