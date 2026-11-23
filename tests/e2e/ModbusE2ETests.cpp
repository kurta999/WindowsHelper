// End-to-end tests for the Modbus master.
//
// The real ModbusMasterSerialPort talks to a simulated slave device across a
// real socket: the production worker thread, AsyncSerial, framing, CRC and
// timeout handling are all in the loop. Every function code the master
// supports is exercised against the device model, and the device model is then
// re-read to prove that the writes actually landed.

#include "ModbusSlave.hpp"
#include "ModbusSlaveService.hpp"
#include "support/ModbusSlaveSimulator.hpp"
#include "support/SerialLinkSupervisor.hpp"
#include "support/SerialWireLink.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <numeric>
#include <stop_token>
#include <thread>

using namespace e2e;

namespace
{
constexpr std::uint8_t SLAVE_ID = 0x11;
constexpr std::uint16_t RESPONSE_TIMEOUT_MS = 1200;

// Number of registers ReadHoldingRegisters/ReadInputRegisters fit into one
// request before it starts splitting the read up.
constexpr std::uint16_t MAX_REGISTERS_PER_REQUEST = 120;

// !\brief Owns a live master talking to a simulated slave over the loopback interface.
class ModbusOverTcpFixture
{
public:
    explicit ModbusOverTcpFixture(ModbusWire wire) :
        slave(wire, SLAVE_ID), server(slave)
    {
        token = source.get_token();
        master.SetStopToken(token);
        master.SetTcp(true);
        master.SetTcpIp("127.0.0.1");
        master.SetTcpPort(server.Port());
        master.SetEnabled(true);
        master.m_ResponseTimeout = RESPONSE_TIMEOUT_MS;
        master.Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(master);
    }

    ~ModbusOverTcpFixture()
    {
        supervisor.reset();
        source.request_stop();
        master.DeInitInternal();
    }

    [[nodiscard]] bool WaitForLink()
    {
        return WaitUntil([this]() { return server.IsConnected() && master.IsOpen(); });
    }

    // The stop token outlives the master on purpose: ModbusMasterSerialPort
    // keeps a pointer to it for the duration of every request.
    std::stop_source source;
    std::stop_token token;
    ModbusSlaveSimulator slave;
    TcpWireServer server;
    ModbusMasterSerialPort master;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
};

class ModbusTcpE2ETest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        fixture = std::make_unique<ModbusOverTcpFixture>(ModbusWire::Tcp);
        ASSERT_TRUE(fixture->WaitForLink()) << "master never connected to the simulated slave";
    }

    void TearDown() override
    {
        fixture.reset();
    }

    ModbusSlaveSimulator& Slave() { return fixture->slave; }
    ModbusMasterSerialPort& Master() { return fixture->master; }
    TcpWireServer& Server() { return fixture->server; }

    std::unique_ptr<ModbusOverTcpFixture> fixture;
};
}

/* --- Function code 0x01, read coil status --- */

TEST_F(ModbusTcpE2ETest, ReadCoilStatusReturnsTheCoilsTheDeviceHolds)
{
    Slave().SetCoil(0x0020, true);
    Slave().SetCoil(0x0022, true);
    Slave().SetCoil(0x0027, true);

    const auto coils = Master().ReadCoilStatus(SLAVE_ID, 0x0020, 10);

    ASSERT_TRUE(coils.has_value()) << "read failed";
    ASSERT_EQ(coils->size(), 2u);  /* Ten coils are packed into two bytes */
    EXPECT_EQ((*coils)[0], 0b10000101);
    EXPECT_EQ((*coils)[1], 0b00000000);
    EXPECT_EQ(Slave().RequestCount(), 1u);
}

/* --- Function code 0x02, read input status --- */

TEST_F(ModbusTcpE2ETest, ReadInputStatusReturnsTheDiscreteInputsTheDeviceHolds)
{
    Slave().SetDiscreteInput(0x0100, true);
    Slave().SetDiscreteInput(0x0103, true);

    const auto inputs = Master().ReadInputStatus(SLAVE_ID, 0x0100, 4);

    ASSERT_TRUE(inputs.has_value());
    ASSERT_EQ(inputs->size(), 1u);
    EXPECT_EQ((*inputs)[0], 0b00001001);
}

/* --- Function code 0x03, read holding registers --- */

TEST_F(ModbusTcpE2ETest, ReadHoldingRegisterPreservesBigEndianWireOrder)
{
    Slave().SetHoldingRegister(0x1234, 0xBEEF);
    Slave().SetHoldingRegister(0x1235, 0x0001);

    const auto registers = Master().ReadHoldingRegister(SLAVE_ID, 0x1234, 2);

    ASSERT_TRUE(registers.has_value());
    ASSERT_EQ(registers->size(), 2u);
    EXPECT_EQ((*registers)[0], 0xBEEF);
    EXPECT_EQ((*registers)[1], 0x0001);
}

TEST_F(ModbusTcpE2ETest, ReadHoldingRegistersSplitsLongReadsIntoSeveralRequests)
{
    constexpr std::uint16_t count = MAX_REGISTERS_PER_REQUEST + 45;
    for(std::uint16_t index = 0; index < count; ++index)
        Slave().SetHoldingRegister(index, static_cast<std::uint16_t>(0x1000 + index));

    const auto registers = Master().ReadHoldingRegisters(SLAVE_ID, 0, count);

    ASSERT_TRUE(registers.has_value());
    ASSERT_EQ(registers->size(), count);
    for(std::uint16_t index = 0; index < count; ++index)
        EXPECT_EQ((*registers)[index], static_cast<std::uint16_t>(0x1000 + index)) << "register " << index;
    EXPECT_EQ(Slave().RequestCount(), 2u) << "the read should have been split in two";
}

/* --- Function code 0x04, read input registers --- */

TEST_F(ModbusTcpE2ETest, ReadInputRegisterReturnsTheInputRegistersTheDeviceHolds)
{
    Slave().SetInputRegister(0x0010, 0x8001);

    const auto registers = Master().ReadInputRegister(SLAVE_ID, 0x0010, 1);

    ASSERT_TRUE(registers.has_value());
    ASSERT_EQ(registers->size(), 1u);
    EXPECT_EQ((*registers)[0], 0x8001);
}

TEST_F(ModbusTcpE2ETest, ReadInputRegistersSplitsLongReadsIntoSeveralRequests)
{
    constexpr std::uint16_t count = MAX_REGISTERS_PER_REQUEST * 2 + 1;
    for(std::uint16_t index = 0; index < count; ++index)
        Slave().SetInputRegister(index, static_cast<std::uint16_t>(index * 3));

    const auto registers = Master().ReadInputRegisters(SLAVE_ID, 0, count);

    ASSERT_TRUE(registers.has_value());
    ASSERT_EQ(registers->size(), count);
    EXPECT_EQ(registers->back(), static_cast<std::uint16_t>((count - 1) * 3));
    EXPECT_EQ(Slave().RequestCount(), 3u);
}

/* --- Function code 0x05, force single coil --- */

TEST_F(ModbusTcpE2ETest, ForceSingleCoilChangesTheCoilInTheDevice)
{
    ASSERT_FALSE(Slave().GetCoil(0x0007));

    const auto set = Master().ForceSingleCoil(SLAVE_ID, 0x0007, true);
    ASSERT_TRUE(set.has_value());
    EXPECT_TRUE(Slave().GetCoil(0x0007));

    const auto cleared = Master().ForceSingleCoil(SLAVE_ID, 0x0007, false);
    ASSERT_TRUE(cleared.has_value());
    EXPECT_FALSE(Slave().GetCoil(0x0007));

    // Reading it back closes the loop through the master rather than through
    // the simulator's own accessors.
    const auto coils = Master().ReadCoilStatus(SLAVE_ID, 0x0007, 1);
    ASSERT_TRUE(coils.has_value());
    EXPECT_EQ((*coils)[0], 0x00);
}

/* --- Function code 0x06, write single register --- */

TEST_F(ModbusTcpE2ETest, WriteHoldingRegisterWritesASingleRegister)
{
    const auto written = Master().WriteHoldingRegister(SLAVE_ID, 0x0042, 1, { 0xCAFE });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(Slave().GetHoldingRegister(0x0042), 0xCAFE);

    const auto request = Slave().LastRequest();
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ((*request)[7], 0x06) << "a single register write must use function code 6";
}

/* --- Function code 0x10, write multiple registers --- */

TEST_F(ModbusTcpE2ETest, WriteHoldingRegisterWritesMultipleRegisters)
{
    const std::vector<std::uint16_t> values{ 0x0001, 0x0002, 0x0003, 0xFFFF };

    const auto written = Master().WriteHoldingRegister(SLAVE_ID, 0x0080,
        static_cast<std::uint16_t>(values.size()), values);

    ASSERT_TRUE(written.has_value());
    for(std::size_t index = 0; index < values.size(); ++index)
        EXPECT_EQ(Slave().GetHoldingRegister(static_cast<std::uint16_t>(0x0080 + index)), values[index]);

    const auto request = Slave().LastRequest();
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ((*request)[7], 0x10) << "a multi register write must use function code 16";

    const auto read_back = Master().ReadHoldingRegister(SLAVE_ID, 0x0080, 4);
    ASSERT_TRUE(read_back.has_value());
    EXPECT_EQ(*read_back, values);
}

TEST_F(ModbusTcpE2ETest, WriteHoldingRegisterRejectsRequestsTheProtocolCannotCarry)
{
    const auto mismatched = Master().WriteHoldingRegister(SLAVE_ID, 0, 2, { 0x0001 });
    ASSERT_FALSE(mismatched.has_value());
    EXPECT_EQ(mismatched.error(), ModbusError::InvalidRequest);
    EXPECT_EQ(Slave().RequestCount(), 0u) << "an invalid request must never reach the wire";
}

/* --- Custom commands --- */

TEST_F(ModbusTcpE2ETest, SendCustomCommandDeliversTheRawResponse)
{
    Slave().SetHoldingRegister(0x0005, 0x1234);

    // Hand-built MBAP frame: transaction 0x0777, one holding register at 0x0005.
    const std::vector<std::uint8_t> frame{ 0x07, 0x77, 0x00, 0x00, 0x00, 0x06,
        SLAVE_ID, 0x03, 0x00, 0x05, 0x00, 0x01 };

    const auto result = Master().SendCustomCommand(frame);

    EXPECT_TRUE(result.Ok()) << "custom command reported an error";
    ASSERT_EQ(result.response.size(), 11u) << "response was: " << ToHex(result.response);
    EXPECT_EQ(result.response[0], 0x07);
    EXPECT_EQ(result.response[1], 0x77);
    EXPECT_EQ(result.response[7], 0x03);
    EXPECT_EQ(result.response[9], 0x12);
    EXPECT_EQ(result.response[10], 0x34);
}

TEST_F(ModbusTcpE2ETest, SendCustomCommandReportsAnExceptionForAnUnsupportedFunction)
{
    const std::vector<std::uint8_t> frame{ 0x00, 0x01, 0x00, 0x00, 0x00, 0x06,
        SLAVE_ID, 0x41, 0x00, 0x00, 0x00, 0x01 };

    const auto result = Master().SendCustomCommand(frame);

    ASSERT_FALSE(result.Ok());
    EXPECT_EQ(*result.error, ModbusError::ExceptionResponse);
}

/* --- Error paths --- */

TEST_F(ModbusTcpE2ETest, AnExceptionResponseIsReportedAsAnExceptionForEveryReadFunction)
{
    struct Case
    {
        const char* name;
        std::uint8_t function_code;
        std::function<bool()> invoke;
    };

    const std::vector<Case> cases{
        { "read coils", 0x01, [this]() { return Master().ReadCoilStatus(SLAVE_ID, 0, 1).has_value(); } },
        { "read inputs", 0x02, [this]() { return Master().ReadInputStatus(SLAVE_ID, 0, 1).has_value(); } },
        { "read holding", 0x03, [this]() { return Master().ReadHoldingRegister(SLAVE_ID, 0, 1).has_value(); } },
        { "read input regs", 0x04, [this]() { return Master().ReadInputRegister(SLAVE_ID, 0, 1).has_value(); } },
        { "force coil", 0x05, [this]() { return Master().ForceSingleCoil(SLAVE_ID, 0, true).has_value(); } },
        { "write register", 0x06, [this]() { return Master().WriteHoldingRegister(SLAVE_ID, 0, 1, { 1 }).has_value(); } },
        { "write registers", 0x10, [this]() { return Master().WriteHoldingRegister(SLAVE_ID, 0, 2, { 1, 2 }).has_value(); } },
    };

    for(const auto& test_case : cases)
    {
        Slave().InjectException(test_case.function_code, ModbusExceptionCode::IllegalDataAddress);
        EXPECT_FALSE(test_case.invoke()) << test_case.name << " should have failed";
    }
}

TEST_F(ModbusTcpE2ETest, AMalformedResponseIsRejectedInsteadOfBeingParsed)
{
    Slave().SetHoldingRegister(0, 0x1111);
    Slave().CorruptNextResponse();  /* The MBAP length no longer describes the payload */

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0, 1);

    // The master sizes the response from the MBAP length field, so a length
    // that overstates the payload reads as a frame that never finished
    // arriving. Either way the registers are not handed to the caller.
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::UnexpectedResponse);
}

TEST_F(ModbusTcpE2ETest, AResponseFromTheWrongUnitIsRejected)
{
    Slave().AnswerWithWrongUnitId(true);

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0, 1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::WrongId);
}

TEST_F(ModbusTcpE2ETest, SilenceFromTheDeviceIsCountedAsATimeout)
{
    Master().ResetTimeoutPackets();
    Slave().DropNextResponses(1);

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0, 1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::UnexpectedResponse);
    EXPECT_EQ(Master().GetTimeoutPackets(), 1u);
    EXPECT_EQ(Slave().RequestCount(), 1u) << "the request did reach the device, the answer did not come back";
}

TEST_F(ModbusTcpE2ETest, TheMasterRecoversAfterTheDeviceDropsTheConnection)
{
    Slave().SetHoldingRegister(0x0001, 0xAAAA);
    const auto initial = Master().ReadHoldingRegister(SLAVE_ID, 0x0001, 1);
    ASSERT_TRUE(initial.has_value());
    EXPECT_EQ(*initial, (std::vector<std::uint16_t>{0xAAAA}));

    const auto connections = Server().AcceptedConnections();
    Slave().SetHoldingRegister(0x0001, 0xBBBB);
    Server().DropConnection();
    ASSERT_TRUE(WaitUntil([&]()
    {
        return Server().AcceptedConnections() > connections && Server().IsConnected() && Master().IsOpen();
    }, 15s)) << "the master never reconnected";

    const auto after_reconnect = Master().ReadHoldingRegister(SLAVE_ID, 0x0001, 1);
    ASSERT_TRUE(after_reconnect.has_value()) << "the link did not recover";
    EXPECT_EQ(*after_reconnect, (std::vector<std::uint16_t>{0xBBBB}));
    EXPECT_EQ(Master().GetTimeoutPackets(), 0u);
}

TEST(ModbusMasterSlaveE2ETest, ExchangesValuesWithTheApplicationSlaveAndReconnectsAfterRestart)
{
    using namespace modbus;
    Slave slave;
    const std::array registers{
        SlaveRegister{SLAVE_ID, SlaveTable::HoldingRegister, 0, 0x1234},
        SlaveRegister{SLAVE_ID + 1, SlaveTable::HoldingRegister, 0, 0x5678}
    };
    slave.Set(registers);

    SlaveService service(slave);
    SlaveOptions options;
    options.port = 0;
    service.Start(options);
    options.port = service.Status().tcp_port;
    ASSERT_NE(options.port, 0);

    std::stop_token token;
    ModbusMasterSerialPort master;
    master.SetStopToken(token);
    master.SetTcp(true);
    master.SetTcpIp("127.0.0.1");
    master.SetTcpPort(options.port);
    master.m_ResponseTimeout = RESPONSE_TIMEOUT_MS;
    master.Init();
    SerialLinkSupervisor supervisor(master);
    ASSERT_TRUE(WaitUntil([&]() { return master.IsOpen() && service.Status().clients == 1; }));

    const auto initial = master.ReadHoldingRegister(SLAVE_ID, 0, 1);
    ASSERT_TRUE(initial.has_value());
    EXPECT_EQ(*initial, (std::vector<std::uint16_t>{0x1234}));
    ASSERT_TRUE(master.WriteHoldingRegister(SLAVE_ID, 0, 1, {0xABCD}).has_value());
    EXPECT_EQ(slave.Registers(SLAVE_ID, SlaveTable::HoldingRegister, 0, 1),
        (std::vector<SlaveRegister>{{SLAVE_ID, SlaveTable::HoldingRegister, 0, 0xABCD}}));

    service.Stop();
    EXPECT_FALSE(service.Status().running);
    ASSERT_TRUE(WaitUntil([&]() { return !master.IsOpen(); }));
    service.Start(options);
    ASSERT_TRUE(WaitUntil([&]() { return master.IsOpen() && service.Status().clients == 1; }, 15s));

    const auto written = master.ReadHoldingRegister(SLAVE_ID, 0, 1);
    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, (std::vector<std::uint16_t>{0xABCD}));
    const auto other_unit = master.ReadHoldingRegister(SLAVE_ID + 1, 0, 1);
    ASSERT_TRUE(other_unit.has_value());
    EXPECT_EQ(*other_unit, (std::vector<std::uint16_t>{0x5678}));
}

TEST_F(ModbusTcpE2ETest, ASlowDeviceStillWithinTheTimeoutIsAnsweredNormally)
{
    Slave().SetHoldingRegister(0x0003, 0x5A5A);
    Slave().SetResponseDelay(std::chrono::milliseconds(200));

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0x0003, 1);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ((*result)[0], 0x5A5A);
}

/* --- Corner cases --- */

TEST_F(ModbusTcpE2ETest, AResponseArrivingInFragmentsIsReassembled)
{
    Slave().SetHoldingRegister(0x0000, 0x1122);
    Slave().SetHoldingRegister(0x0001, 0x3344);
    Slave().SetHoldingRegister(0x0002, 0x5566);
    Slave().SetResponseFragmentation(1);  /* One byte per write, as a slow link would */

    const auto registers = Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 3);

    ASSERT_TRUE(registers.has_value()) << "the fragmented response was not reassembled";
    EXPECT_EQ(*registers, (std::vector<std::uint16_t>{ 0x1122, 0x3344, 0x5566 }));
}

TEST_F(ModbusTcpE2ETest, AnAnswerThatArrivesAfterTheMasterGaveUpIsNotUsedForTheNextRequest)
{
    Slave().SetHoldingRegister(0x0000, 0x1111);
    Slave().SetHoldingRegister(0x0010, 0x2222);

    // The device answers the first read long after the master stopped waiting,
    // so the stale answer is still on the wire when the second read goes out.
    // Its transaction id is the only thing telling the two apart.
    Slave().DelayNextResponses(1, std::chrono::milliseconds(RESPONSE_TIMEOUT_MS + 600));

    const auto timed_out = Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 1);
    ASSERT_FALSE(timed_out.has_value());
    EXPECT_EQ(timed_out.error(), ModbusError::UnexpectedResponse);

    const auto second = Master().ReadHoldingRegister(SLAVE_ID, 0x0010, 1);
    ASSERT_FALSE(second.has_value()) << "the stale answer was accepted as the new one";
    EXPECT_EQ(second.error(), ModbusError::WrongTransactionId);
}

TEST_F(ModbusTcpE2ETest, AResponseCarryingAnotherFunctionCodeIsRejected)
{
    Slave().SetHoldingRegister(0x0000, 0x1234);
    Slave().AnswerWithWrongFunctionCode(true);

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::UnexpectedResponse);
}

TEST_F(ModbusTcpE2ETest, AResponseWhoseByteCountDisagreesWithItsPayloadIsRejected)
{
    Slave().SetHoldingRegister(0x0000, 0x1234);
    Slave().SetHoldingRegister(0x0001, 0x5678);
    Slave().OverrideNextByteCount(2);  /* Claims one register while carrying two */

    const auto result = Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 2);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::InvalidLength);
}

TEST_F(ModbusTcpE2ETest, ReadsAtTheRequestSplittingBoundaryUseTheExpectedNumberOfRequests)
{
    for(std::uint16_t index = 0; index <= MAX_REGISTERS_PER_REQUEST; ++index)
        Slave().SetHoldingRegister(index, index);

    const auto exactly_one_request = Master().ReadHoldingRegisters(SLAVE_ID, 0, MAX_REGISTERS_PER_REQUEST);
    ASSERT_TRUE(exactly_one_request.has_value());
    EXPECT_EQ(exactly_one_request->size(), MAX_REGISTERS_PER_REQUEST);
    EXPECT_EQ(Slave().RequestCount(), 1u) << "the largest single request must not be split";

    const auto one_more = Master().ReadHoldingRegisters(SLAVE_ID, 0,
        static_cast<std::uint16_t>(MAX_REGISTERS_PER_REQUEST + 1));
    ASSERT_TRUE(one_more.has_value());
    EXPECT_EQ(one_more->size(), MAX_REGISTERS_PER_REQUEST + 1);
    EXPECT_EQ(Slave().RequestCount(), 3u) << "one register more needs a second request";
    EXPECT_EQ(one_more->back(), MAX_REGISTERS_PER_REQUEST);
}

TEST_F(ModbusTcpE2ETest, CoilCountsAroundAByteBoundaryArePackedCorrectly)
{
    for(std::uint16_t index = 0; index < 9; ++index)
        Slave().SetCoil(index, index % 2 == 0);

    const auto eight = Master().ReadCoilStatus(SLAVE_ID, 0, 8);
    ASSERT_TRUE(eight.has_value());
    ASSERT_EQ(eight->size(), 1u) << "eight coils fit in exactly one byte";
    EXPECT_EQ((*eight)[0], 0b01010101);

    const auto nine = Master().ReadCoilStatus(SLAVE_ID, 0, 9);
    ASSERT_TRUE(nine.has_value());
    ASSERT_EQ(nine->size(), 2u) << "the ninth coil starts a second byte";
    EXPECT_EQ((*nine)[1], 0b00000001);
}

TEST_F(ModbusTcpE2ETest, ARequestForZeroItemsNeverReachesTheWire)
{
    EXPECT_FALSE(Master().ReadCoilStatus(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().ReadInputStatus(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().ReadHoldingRegister(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().ReadInputRegister(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().ReadHoldingRegisters(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().ReadInputRegisters(SLAVE_ID, 0, 0).has_value());
    EXPECT_FALSE(Master().WriteHoldingRegister(SLAVE_ID, 0, 0, {}).has_value());

    EXPECT_EQ(Slave().RequestCount(), 0u);
}

TEST_F(ModbusTcpE2ETest, AWriteAtTheLargestAllowedSizeSucceedsAndOneMoreIsRefused)
{
    constexpr std::uint16_t max_registers = 123;
    std::vector<std::uint16_t> values(max_registers);
    std::iota(values.begin(), values.end(), static_cast<std::uint16_t>(1));

    const auto largest = Master().WriteHoldingRegister(SLAVE_ID, 0, max_registers, values);
    ASSERT_TRUE(largest.has_value()) << "123 registers is the most a single write can carry";
    EXPECT_EQ(Slave().GetHoldingRegister(max_registers - 1), max_registers);

    values.push_back(0xFFFF);
    const auto too_large = Master().WriteHoldingRegister(SLAVE_ID, 0,
        static_cast<std::uint16_t>(values.size()), values);
    ASSERT_FALSE(too_large.has_value());
    EXPECT_EQ(too_large.error(), ModbusError::InvalidRequest);
}

TEST_F(ModbusTcpE2ETest, AReadAtTheTopOfTheAddressSpaceIsAccepted)
{
    Slave().SetHoldingRegister(0xFFFF, 0xABCD);

    const auto last = Master().ReadHoldingRegister(SLAVE_ID, 0xFFFF, 1);
    ASSERT_TRUE(last.has_value());
    EXPECT_EQ((*last)[0], 0xABCD);

    // One register past the end wraps the 16 bit address space and has to be
    // refused before anything is sent.
    const auto request_count = Slave().RequestCount();
    EXPECT_FALSE(Master().ReadHoldingRegister(SLAVE_ID, 0xFFFF, 2).has_value());
    EXPECT_EQ(Slave().RequestCount(), request_count);
}

TEST_F(ModbusTcpE2ETest, TheMasterKeepsWorkingAfterATimeout)
{
    Slave().SetHoldingRegister(0x0005, 0x4242);
    Slave().DropNextResponses(1);

    EXPECT_FALSE(Master().ReadHoldingRegister(SLAVE_ID, 0x0005, 1).has_value());

    const auto recovered = Master().ReadHoldingRegister(SLAVE_ID, 0x0005, 1);
    ASSERT_TRUE(recovered.has_value()) << "the master did not recover from a single lost answer";
    EXPECT_EQ((*recovered)[0], 0x4242);
    EXPECT_EQ(Master().GetTimeoutPackets(), 0u) << "a successful exchange clears the timeout counter";
}

TEST_F(ModbusTcpE2ETest, RequestsFromSeveralThreadsAreSerialisedAndEachGetsItsOwnAnswer)
{
    constexpr int thread_count = 4;
    constexpr int reads_per_thread = 5;
    for(std::uint16_t index = 0; index < thread_count; ++index)
        Slave().SetHoldingRegister(index, static_cast<std::uint16_t>(0xA000 + index));

    std::vector<std::thread> threads;
    std::atomic_int failures{ 0 };
    for(int index = 0; index < thread_count; ++index)
    {
        threads.emplace_back([this, index, &failures]()
        {
            for(int repeat = 0; repeat < reads_per_thread; ++repeat)
            {
                const auto value = Master().ReadHoldingRegister(SLAVE_ID, static_cast<std::uint16_t>(index), 1);
                if(!value.has_value() || (*value)[0] != static_cast<std::uint16_t>(0xA000 + index))
                    ++failures;
            }
        });
    }
    for(auto& thread : threads)
        thread.join();

    EXPECT_EQ(failures.load(), 0) << "answers were mixed up between concurrent callers";
    EXPECT_EQ(Slave().RequestCount(), std::size_t{ thread_count * reads_per_thread });
}

TEST_F(ModbusTcpE2ETest, AnExceptionForOneRequestDoesNotDisturbTheNextOne)
{
    Slave().SetHoldingRegister(0x0000, 0x7777);
    Slave().InjectException(0x03, ModbusExceptionCode::SlaveDeviceFailure);

    EXPECT_FALSE(Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 1).has_value());

    const auto after = Master().ReadHoldingRegister(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(after.has_value()) << "the exception left the receive buffer dirty";
    EXPECT_EQ((*after)[0], 0x7777);
}

/* --- Modbus RTU over a virtual serial pair --- */

namespace
{
constexpr const char* MASTER_PORT_VARIABLE = "WINDOWSHELPER_E2E_RTU_MASTER_PORT";
constexpr const char* DEVICE_PORT_VARIABLE = "WINDOWSHELPER_E2E_RTU_DEVICE_PORT";
constexpr unsigned RTU_BAUD_RATE = 115200;

class ModbusRtuE2ETest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto master_port = SerialPortFromEnvironment(MASTER_PORT_VARIABLE);
        const auto device_port = SerialPortFromEnvironment(DEVICE_PORT_VARIABLE);
        if(!master_port || !device_port)
        {
            GTEST_SKIP() << "set " << MASTER_PORT_VARIABLE << " and " << DEVICE_PORT_VARIABLE
                         << " to the two ends of a virtual serial pair to run the RTU tests";
        }

        slave = std::make_unique<ModbusSlaveSimulator>(ModbusWire::Rtu, SLAVE_ID);
        link = std::make_unique<SerialWireLink>(*device_port, RTU_BAUD_RATE, *slave);
        ASSERT_TRUE(link->IsOpen()) << "could not open the device end of the serial pair";

        token = source.get_token();
        master = std::make_unique<ModbusMasterSerialPort>();
        master->SetStopToken(token);
        master->SetTcp(false);
        master->SetSerialDevicePath(SerialDeviceName(*master_port));
        master->SetBaudrate(RTU_BAUD_RATE);
        master->SetEnabled(true);
        master->m_ResponseTimeout = RESPONSE_TIMEOUT_MS;
        master->Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(*master);

        ASSERT_TRUE(WaitUntil([this]() { return master->IsOpen(); }))
            << "could not open the master end of the serial pair";
        EXPECT_EQ(master->GetBaudrate(), RTU_BAUD_RATE);
    }

    void TearDown() override
    {
        supervisor.reset();
        source.request_stop();
        master.reset();
        link.reset();
        slave.reset();
    }

    std::unique_ptr<ModbusSlaveSimulator> slave;
    std::unique_ptr<SerialWireLink> link;
    std::unique_ptr<ModbusMasterSerialPort> master;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
    std::stop_source source;
    std::stop_token token;
};
}

TEST_F(ModbusRtuE2ETest, EverySupportedFunctionCodeRoundTripsOverSerial)
{
    slave->SetCoil(0x0000, true);
    slave->SetDiscreteInput(0x0000, true);
    slave->SetHoldingRegister(0x0000, 0x1234);
    slave->SetInputRegister(0x0000, 0x4321);

    const auto coils = master->ReadCoilStatus(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(coils.has_value());
    EXPECT_EQ((*coils)[0], 0x01);

    const auto inputs = master->ReadInputStatus(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(inputs.has_value());
    EXPECT_EQ((*inputs)[0], 0x01);

    const auto holding = master->ReadHoldingRegister(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(holding.has_value());
    EXPECT_EQ((*holding)[0], 0x1234);

    const auto input_registers = master->ReadInputRegister(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(input_registers.has_value());
    EXPECT_EQ((*input_registers)[0], 0x4321);

    ASSERT_TRUE(master->ForceSingleCoil(SLAVE_ID, 0x0001, true).has_value());
    EXPECT_TRUE(slave->GetCoil(0x0001));

    ASSERT_TRUE(master->WriteHoldingRegister(SLAVE_ID, 0x0010, 1, { 0x00FF }).has_value());
    EXPECT_EQ(slave->GetHoldingRegister(0x0010), 0x00FF);

    ASSERT_TRUE(master->WriteHoldingRegister(SLAVE_ID, 0x0020, 3, { 0x1111, 0x2222, 0x3333 }).has_value());
    EXPECT_EQ(slave->GetHoldingRegister(0x0021), 0x2222);
}

TEST_F(ModbusRtuE2ETest, ACorruptedCrcIsRejectedAndTheNextReadSucceeds)
{
    slave->SetHoldingRegister(0x0000, 0x1234);
    slave->CorruptNextResponse();

    const auto result = master->ReadHoldingRegister(SLAVE_ID, 0x0000, 1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::Crc);

    const auto next = master->ReadHoldingRegister(SLAVE_ID, 0x0000, 1);
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(*next, (std::vector<std::uint16_t>{0x1234}));
}

TEST_F(ModbusRtuE2ETest, ThePortCanBeReopenedAndCarryASecondExchange)
{
    slave->SetHoldingRegister(0, 0x1234);
    const auto initial = master->ReadHoldingRegister(SLAVE_ID, 0, 1);
    ASSERT_TRUE(initial.has_value());
    EXPECT_EQ(*initial, (std::vector<std::uint16_t>{0x1234}));

    supervisor.reset();
    master->Close();
    EXPECT_EQ(master->GetConnectionState(), SerialPortConnectionState::Disconnected);
    slave->SetHoldingRegister(0, 0x5678);
    master->Open();
    ASSERT_TRUE(master->IsOpen());

    const auto reopened = master->ReadHoldingRegister(SLAVE_ID, 0, 1);
    ASSERT_TRUE(reopened.has_value());
    EXPECT_EQ(*reopened, (std::vector<std::uint16_t>{0x5678}));
}

TEST_F(ModbusRtuE2ETest, AnExceptionResponseIsReportedOverSerial)
{
    slave->InjectException(0x03, ModbusExceptionCode::SlaveDeviceFailure);

    const auto result = master->ReadHoldingRegister(SLAVE_ID, 0x0000, 1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ModbusError::ExceptionResponse);
}
