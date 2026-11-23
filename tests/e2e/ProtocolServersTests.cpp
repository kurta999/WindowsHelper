#include "ModbusSlave.hpp"
#include "ModbusSlaveService.hpp"
#include "MqttBroker.hpp"

#include <utility>
#include <boost/asio.hpp>
#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <span>
#include <thread>

namespace
{
using namespace modbus;
using Bytes = std::vector<std::uint8_t>;

class ModbusSlaveTest : public testing::Test
{
protected:
    ModbusSlaveTest()
    {
        const std::array entries{
            SlaveRegister{1, SlaveTable::Coil, 0, 1},
            SlaveRegister{1, SlaveTable::Coil, 1, 0},
            SlaveRegister{1, SlaveTable::DiscreteInput, 0, 1},
            SlaveRegister{1, SlaveTable::HoldingRegister, 0, 0xabcd},
            SlaveRegister{1, SlaveTable::HoldingRegister, 1, 0x1234},
            SlaveRegister{1, SlaveTable::HoldingRegister, 65535, 0xbbbb},
            SlaveRegister{1, SlaveTable::InputRegister, 0, 0x1010},
            SlaveRegister{2, SlaveTable::HoldingRegister, 0, 0x4321}
        };
        slave.Set(entries);
    }

    Bytes Request(std::initializer_list<std::uint8_t> pdu, std::uint8_t unit = 1)
    {
        Bytes frame{0x12, 0x34, 0, 0, 0, static_cast<std::uint8_t>(pdu.size() + 1), unit};
        frame.insert(frame.end(), pdu.begin(), pdu.end());
        const auto reply = slave.ReplyTcp(frame);
        if(reply.size() < 8)
        {
            ADD_FAILURE() << "No Modbus reply";
            return {};
        }
        EXPECT_EQ(Bytes(reply.begin(), reply.begin() + 4), (Bytes{0x12, 0x34, 0, 0}));
        EXPECT_EQ(reply[5], reply.size() - 6);
        EXPECT_EQ(reply[6], unit);
        return {reply.begin() + 7, reply.end()};
    }

    Slave slave;
};

TEST_F(ModbusSlaveTest, ReadsAllTablesAndAddressesEachUnitIndependently)
{
    EXPECT_EQ(Request({1, 0, 0, 0, 2}), (Bytes{1, 1, 1}));
    EXPECT_EQ(Request({2, 0, 0, 0, 1}), (Bytes{2, 1, 1}));
    EXPECT_EQ(Request({3, 0, 0, 0, 2}), (Bytes{3, 4, 0xab, 0xcd, 0x12, 0x34}));
    EXPECT_EQ(Request({4, 0, 0, 0, 1}), (Bytes{4, 2, 0x10, 0x10}));
    EXPECT_EQ(Request({3, 0, 0, 0, 1}, 2), (Bytes{3, 2, 0x43, 0x21}));
    EXPECT_EQ(Request({3, 0, 0, 0, 1}, 42), (Bytes{0x83, 11}));
    EXPECT_EQ(Request({3, 0xff, 0xff, 0, 1}), (Bytes{3, 2, 0xbb, 0xbb}));
    EXPECT_EQ(Request({3, 0xff, 0xff, 0, 2}), (Bytes{0x83, 2}));
    EXPECT_EQ(Request({3, 0, 0, 0, 126}), (Bytes{0x83, 3}));
    EXPECT_EQ(Request({7}), (Bytes{0x87, 1}));
}

TEST_F(ModbusSlaveTest, ValidatesWritesBeforeMutationAndReadsAfterWriting)
{
    EXPECT_EQ(Request({5, 0, 1, 0xff, 0}), (Bytes{5, 0, 1, 0xff, 0}));
    EXPECT_EQ(Request({5, 0, 1, 0, 1}), (Bytes{0x85, 3}));
    EXPECT_EQ(Request({15, 0, 0, 0, 2, 1, 2}), (Bytes{15, 0, 0, 0, 2}));
    EXPECT_EQ(Request({1, 0, 0, 0, 2}), (Bytes{1, 1, 2}));
    EXPECT_EQ(Request({6, 0, 0, 0x11, 0x22}), (Bytes{6, 0, 0, 0x11, 0x22}));
    EXPECT_EQ(Request({22, 0, 0, 0xff, 0, 0, 0xee}), (Bytes{22, 0, 0, 0xff, 0, 0, 0xee}));
    EXPECT_EQ(Request({16, 0, 1, 0, 2, 4, 0, 1, 0, 2}), (Bytes{0x90, 2}));
    EXPECT_EQ(Request({23, 0, 3, 0, 1, 0, 1, 0, 1, 2, 0, 5}), (Bytes{0x97, 2}));
    EXPECT_EQ(Request({3, 0, 0, 0, 2}), (Bytes{3, 4, 0x11, 0xee, 0x12, 0x34}));
    EXPECT_EQ(Request({23, 0, 0, 0, 2, 0, 1, 0, 1, 2, 0, 5}), (Bytes{23, 4, 0x11, 0xee, 0, 5}));
    EXPECT_EQ(Request({16, 0, 0, 0, 2, 4, 0, 1, 0, 2}), (Bytes{16, 0, 0, 0, 2}));
    EXPECT_EQ(Request({3, 0, 0, 0, 2}), (Bytes{3, 4, 0, 1, 0, 2}));

    const auto id = Request({43, 14, 1, 0});
    ASSERT_GE(id.size(), 7u);
    EXPECT_EQ(Bytes(id.begin(), id.begin() + 7), (Bytes{43, 14, 1, 0x81, 0, 0, 3}));
    EXPECT_EQ(Request({43, 14, 4, 3}), (Bytes{0xab, 2}));
}

TEST_F(ModbusSlaveTest, ChecksRtuCrcAndAppliesBroadcastWritesWithoutReplies)
{
    // Standalone wire vectors with Modbus CRC in least-significant-byte order.
    const Bytes write{0x00, 0x06, 0x00, 0x00, 0x00, 0x01, 0x49, 0xdb};
    EXPECT_TRUE(slave.ReplyRtu(Bytes{0, 6, 0, 0, 0, 1, 0, 0}).empty());
    EXPECT_EQ(Request({3, 0, 0, 0, 1}), (Bytes{3, 2, 0xab, 0xcd}));
    EXPECT_TRUE(slave.ReplyRtu(write).empty());
    EXPECT_EQ(Request({3, 0, 0, 0, 1}), (Bytes{3, 2, 0, 1}));
    EXPECT_EQ(Request({3, 0, 0, 0, 1}, 2), (Bytes{3, 2, 0, 1}));
    EXPECT_EQ(slave.ReplyRtu(Bytes{1, 3, 0, 0, 0, 1, 0x84, 0x0a}), (Bytes{1, 3, 2, 0, 1, 0x79, 0x84}));
}

TEST_F(ModbusSlaveTest, RejectsMalformedTcpWritesWithoutRecordingOrChangingRegisters)
{
    const Bytes write{0x12, 0x34, 0, 0, 0, 6, 1, 6, 0, 0, 0xca, 0xfe};
    for(std::size_t size = 0; size < write.size(); ++size)
        EXPECT_TRUE(slave.ReplyTcp(std::span(write).first(size)).empty()) << "prefix length " << size;

    auto malformed = write;
    malformed[3] = 1;
    EXPECT_TRUE(slave.ReplyTcp(malformed).empty()) << "nonzero MBAP protocol identifier";
    malformed = write;
    malformed[5] = 255;
    EXPECT_TRUE(slave.ReplyTcp(malformed).empty()) << "MBAP length above the limit";
    malformed = write;
    malformed.push_back(0);
    EXPECT_TRUE(slave.ReplyTcp(malformed).empty()) << "trailing data beyond the MBAP length";

    EXPECT_TRUE(slave.Requests().empty());
    EXPECT_EQ(slave.Registers(1, SlaveTable::HoldingRegister, 0, 1),
        (std::vector<SlaveRegister>{{1, SlaveTable::HoldingRegister, 0, 0xabcd}}));
    EXPECT_EQ(slave.ReplyTcp(write), write);
    EXPECT_EQ(slave.Requests(), (std::vector<SlaveRequest>{{false, 1, 6, 0}}));
    EXPECT_EQ(slave.Registers(1, SlaveTable::HoldingRegister, 0, 1),
        (std::vector<SlaveRegister>{{1, SlaveTable::HoldingRegister, 0, 0xcafe}}));
}

TEST_F(ModbusSlaveTest, AcceptsFragmentedAndPipelinedTcpAndReleasesPortOnStop)
{
    namespace asio = boost::asio;
    using asio::ip::tcp;
    SlaveService service(slave);
    SlaveOptions options;
    options.port = 0;
    service.Start(options);
    options.port = service.Status().tcp_port;
    ASSERT_NE(options.port, 0);
    asio::io_context io;
    tcp::socket client(io);
    client.connect({asio::ip::address_v4::loopback(), options.port});
    const Bytes first{0, 1, 0};
    const Bytes rest{0, 0, 6, 1, 3, 0, 0, 0, 1, 0, 2, 0, 0, 0, 6, 2, 3, 0, 0, 0, 1};
    asio::write(client, asio::buffer(first));
    asio::write(client, asio::buffer(rest));
    std::array<std::uint8_t, 22> replies{};
    asio::steady_timer timeout(io, std::chrono::seconds(3));
    timeout.async_wait([&](const boost::system::error_code& error)
    {
        if(!error)
            client.close();
    });
    asio::async_read(client, asio::buffer(replies), [&](const boost::system::error_code& error, std::size_t count)
    {
        EXPECT_FALSE(error);
        EXPECT_EQ(count, replies.size());
        timeout.cancel();
    });
    io.run();
    EXPECT_EQ(Bytes(replies.begin(), replies.end()),
        (Bytes{0, 1, 0, 0, 0, 5, 1, 3, 2, 0xab, 0xcd, 0, 2, 0, 0, 0, 5, 2, 3, 2, 0x43, 0x21}));
    service.Stop();
    EXPECT_NO_THROW(service.Start(options));
}

TEST_F(ModbusSlaveTest, ExchangesRtuFramesOverAVirtualSerialPair)
{
    const auto* server_name = std::getenv("WINDOWSHELPER_SLAVE_RTU_PORT");
    const auto* client_name = std::getenv("WINDOWSHELPER_SLAVE_RTU_CLIENT_PORT");
    if(!server_name || !client_name)
        GTEST_SKIP() << "Supply a connected virtual serial pair.";

    namespace asio = boost::asio;
    using Port = asio::serial_port;
    SlaveOptions options;
    options.tcp = false;
    options.rtu = true;
    options.serial_device = server_name;
    options.baud = 9600;
    options.parity = SerialParity::None;
    options.stop_bits = 2;
    SlaveService service(slave);
    service.Start(options);

    asio::io_context io;
    Port client(io, client_name);
    client.set_option(Port::baud_rate(options.baud));
    client.set_option(Port::character_size(8));
    client.set_option(Port::parity(Port::parity::none));
    client.set_option(Port::stop_bits(Port::stop_bits::two));
    client.set_option(Port::flow_control(Port::flow_control::none));
    auto read_register = [&](Bytes request, const Bytes& expected)
    {
        io.restart();
        asio::write(client, asio::buffer(request));
        Bytes reply(expected.size());
        asio::steady_timer timeout(io, std::chrono::seconds(2));
        timeout.async_wait([&](const boost::system::error_code& error)
        {
            if(!error)
                client.cancel();
        });
        asio::async_read(client, asio::buffer(reply), [&](const boost::system::error_code& error, std::size_t count)
        {
            EXPECT_FALSE(error);
            EXPECT_EQ(count, expected.size());
            timeout.cancel();
        });
        io.run();
        EXPECT_EQ(reply, expected);
    };
    read_register({1, 3, 0, 0, 0, 1, 0x84, 0x0a}, {1, 3, 2, 0xab, 0xcd, 0x06, 0xe1});
    asio::write(client, asio::buffer(Bytes{0, 6, 0, 0, 0, 1, 0x49, 0xdb}));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    read_register({2, 3, 0, 0, 0, 1, 0x84, 0x39}, {2, 3, 2, 0, 1, 0x3d, 0x84});
}

TEST(MqttBrokerConfig, RejectsUnsafeOrConflictingListeners)
{
    mqtt::BrokerOptions options;
    options.data_directory = ".";
    EXPECT_NE(mqtt::BrokerConfiguration(options).find("listener 1883 127.0.0.1"), std::string::npos);
    options.address = "0.0.0.0";
    EXPECT_THROW((void)mqtt::BrokerConfiguration(options), std::invalid_argument);
    options.address = "127.0.0.1";
    options.listeners.push_back({1883, true, false});
    EXPECT_THROW((void)mqtt::BrokerConfiguration(options), std::invalid_argument);
    options.listeners.pop_back();
    options.listeners.push_back({8883, false, true});
    EXPECT_THROW((void)mqtt::BrokerConfiguration(options), std::invalid_argument);
}
}
