#include <gtest/gtest.h>

#include "utils/AsyncSerial.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
#ifdef PGL_LINUX_TEST_PROGRESS
void LinuxTestTrace(const char* message)
{
    std::fprintf(stderr, "[LINUX TEST] %s\n", message);
    std::fflush(stderr);
}
#else
void LinuxTestTrace(const char*)
{
}
#endif

bool WaitUntil(const std::function<bool()>& predicate, std::chrono::milliseconds timeout = 3s)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while(std::chrono::steady_clock::now() < deadline)
    {
        if(predicate())
            return true;
        std::this_thread::sleep_for(10ms);
    }
    return predicate();
}

uint16_t GetUnusedLocalTcpPort()
{
    boost::asio::io_context io;
    boost::asio::ip::tcp::acceptor acceptor(io, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), 0));
    return acceptor.local_endpoint().port();
}

class LocalTcpServer
{
public:
    enum class Mode
    {
        Echo,
        CloseAfterAccept,
        CloseOnDropCommand,
    };

    explicit LocalTcpServer(Mode mode, uint16_t port = 0) :
        m_acceptor(m_io, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), port)),
        m_mode(mode),
        m_port(m_acceptor.local_endpoint().port())
    {
        boost::system::error_code ec;
        m_acceptor.non_blocking(true, ec);
        if(ec)
            throw boost::system::system_error(ec);

        m_thread = std::thread([this]() { AcceptLoop(); });
        LinuxTestTrace("LocalTcpServer started");
    }

    ~LocalTcpServer()
    {
        LinuxTestTrace("LocalTcpServer shutdown begin");
        m_running = false;
        boost::system::error_code ec;
        m_acceptor.close(ec);

        LinuxTestTrace("LocalTcpServer joining accept thread");
        if(m_thread.joinable())
            m_thread.join();
        LinuxTestTrace("LocalTcpServer accept thread joined");

        {
            std::scoped_lock lock(m_clientSocketsMutex);
            for(auto& socket : m_clientSockets)
            {
                socket->shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
                socket->close(ec);
            }
        }

        LinuxTestTrace("LocalTcpServer joining client threads");
        for(auto& thread : m_clientThreads)
        {
            if(thread.joinable())
                thread.join();
        }
        LinuxTestTrace("LocalTcpServer shutdown complete");
    }

    uint16_t Port() const
    {
        return m_port;
    }

private:
    void AcceptLoop()
    {
        while(m_running)
        {
            boost::asio::ip::tcp::socket socket(m_io);
            boost::system::error_code ec;
            m_acceptor.accept(socket, ec);
            if(ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
            {
                std::this_thread::sleep_for(10ms);
                continue;
            }
            if(ec)
                break;

            auto client_socket = std::make_shared<boost::asio::ip::tcp::socket>(std::move(socket));
            {
                std::scoped_lock lock(m_clientSocketsMutex);
                m_clientSockets.push_back(client_socket);
            }

            m_clientThreads.emplace_back([this, client_socket]() mutable
            {
                HandleClient(client_socket);
            });
        }
    }

    void HandleClient(std::shared_ptr<boost::asio::ip::tcp::socket> socket)
    {
        auto close_socket = [&]()
        {
            boost::system::error_code ec;
            socket->shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
            socket->close(ec);
        };

        if(m_mode == Mode::CloseAfterAccept)
        {
            close_socket();
            return;
        }

        std::array<char, 256> buffer{};
        for(;;)
        {
            boost::system::error_code ec;
            const size_t read = socket->read_some(boost::asio::buffer(buffer), ec);
            if(ec)
            {
                close_socket();
                return;
            }

            const std::string received(buffer.data(), read);
            if(m_mode == Mode::CloseOnDropCommand && received == "drop")
            {
                close_socket();
                return;
            }

            boost::asio::write(*socket, boost::asio::buffer(buffer.data(), read), ec);
            if(ec)
            {
                close_socket();
                return;
            }
        }
    }

    boost::asio::io_context m_io;
    boost::asio::ip::tcp::acceptor m_acceptor;
    Mode m_mode;
    uint16_t m_port = 0;
    std::atomic_bool m_running{ true };
    std::thread m_thread;
    std::mutex m_clientSocketsMutex;
    std::vector<std::shared_ptr<boost::asio::ip::tcp::socket>> m_clientSockets;
    std::vector<std::thread> m_clientThreads;
};

bool SendAndWaitForEcho(CallbackAsyncSerial& serial, std::mutex& mutex, std::string& received, const std::string& payload)
{
    {
        std::scoped_lock lock(mutex);
        received.clear();
    }

    EXPECT_NO_THROW(serial.writeString(payload));
    return WaitUntil([&]()
    {
        std::scoped_lock lock(mutex);
        return received == payload;
    });
}
}

TEST(AsyncSerialTcp, ConnectsWritesReceivesAndCloses)
{
    LinuxTestTrace("phase: constructing echo server and client");
    LocalTcpServer server(LocalTcpServer::Mode::Echo);
    CallbackAsyncSerial serial;

    std::mutex mutex;
    std::string received;
    serial.setCallback([&](const char* data, size_t len)
    {
        std::scoped_lock lock(mutex);
        received.append(data, len);
    });

    LinuxTestTrace("phase: opening client connection");
    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());
    EXPECT_FALSE(serial.errorStatus());

    LinuxTestTrace("phase: sending echo payload");
    EXPECT_NO_THROW(serial.writeString("hello"));
    ASSERT_TRUE(WaitUntil([&]()
    {
        std::scoped_lock lock(mutex);
        return received == "hello";
    }));

    LinuxTestTrace("phase: closing client connection");
    EXPECT_NO_THROW(serial.close());
    EXPECT_FALSE(serial.isOpen());
    LinuxTestTrace("phase: test body complete");
}

TEST(AsyncSerialTcp, RemoteCloseMarksConnectionClosedAndErrored)
{
    LocalTcpServer server(LocalTcpServer::Mode::CloseAfterAccept);
    CallbackAsyncSerial serial;

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());

    EXPECT_TRUE(WaitUntil([&]() { return !serial.isOpen() && serial.errorStatus(); }));
    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, CanReconnectAfterRemoteDisconnect)
{
    LocalTcpServer server(LocalTcpServer::Mode::CloseOnDropCommand);
    CallbackAsyncSerial serial;

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());
    EXPECT_NO_THROW(serial.writeString("drop"));
    ASSERT_TRUE(WaitUntil([&]() { return !serial.isOpen() && serial.errorStatus(); }));

    std::mutex mutex;
    std::string received;
    serial.setCallback([&](const char* data, size_t len)
    {
        std::scoped_lock lock(mutex);
        received.append(data, len);
    });

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());
    EXPECT_FALSE(serial.errorStatus());

    EXPECT_NO_THROW(serial.writeString("again"));
    ASSERT_TRUE(WaitUntil([&]()
    {
        std::scoped_lock lock(mutex);
        return received == "again";
    }));

    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, FailedConnectDoesNotLeaveConnectionOpen)
{
    CallbackAsyncSerial serial;

    EXPECT_NO_THROW(serial.open("127.0.0.1", static_cast<uint16_t>(1)));

    EXPECT_FALSE(serial.isOpen());
    EXPECT_TRUE(serial.errorStatus());
    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, InvalidEndpointOperationsDoNotThrow)
{
    CallbackAsyncSerial serial;
    std::vector<char> payload{ 'x', 'y', 'z' };

    EXPECT_NO_THROW(serial.open("not an ip address", static_cast<uint16_t>(502)));
    EXPECT_FALSE(serial.isOpen());
    EXPECT_TRUE(serial.errorStatus());

    EXPECT_NO_THROW(serial.writeString("after failed open"));
    EXPECT_NO_THROW(serial.write(payload));
    EXPECT_NO_THROW(serial.write(payload.data(), payload.size()));
    EXPECT_NO_THROW(serial.close());
    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, RefusedConnectionOperationsDoNotThrow)
{
    CallbackAsyncSerial serial;
    std::vector<char> payload{ 'x', 'y', 'z' };

    EXPECT_NO_THROW(serial.open("127.0.0.1", static_cast<uint16_t>(1)));
    EXPECT_FALSE(serial.isOpen());
    EXPECT_TRUE(serial.errorStatus());

    EXPECT_NO_THROW(serial.writeString("after refused connect"));
    EXPECT_NO_THROW(serial.write(payload));
    EXPECT_NO_THROW(serial.write(payload.data(), payload.size()));
    EXPECT_NO_THROW(serial.close());
    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, RemoteDisconnectOperationsDoNotThrow)
{
    LocalTcpServer server(LocalTcpServer::Mode::CloseAfterAccept);
    CallbackAsyncSerial serial;
    std::vector<char> payload{ 'x', 'y', 'z' };

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());
    ASSERT_TRUE(WaitUntil([&]() { return !serial.isOpen() && serial.errorStatus(); }));

    EXPECT_NO_THROW(serial.writeString("after remote close"));
    EXPECT_NO_THROW(serial.write(payload));
    EXPECT_NO_THROW(serial.write(payload.data(), payload.size()));
    EXPECT_NO_THROW(serial.close());
    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, ConnectsAfterServerBecomesAvailableAfterDelay)
{
    const uint16_t port = GetUnusedLocalTcpPort();
    CallbackAsyncSerial serial;

    std::mutex mutex;
    std::string received;
    serial.setCallback([&](const char* data, size_t len)
    {
        std::scoped_lock lock(mutex);
        received.append(data, len);
    });

    std::unique_ptr<LocalTcpServer> server;
    std::exception_ptr server_exception;
    std::thread delayed_server([&]()
    {
        std::this_thread::sleep_for(3s);
        try
        {
            server = std::make_unique<LocalTcpServer>(LocalTcpServer::Mode::Echo, port);
        }
        catch(...)
        {
            server_exception = std::current_exception();
        }
    });

    bool saw_failed_connect = false;
    const auto deadline = std::chrono::steady_clock::now() + 7s;
    while(std::chrono::steady_clock::now() < deadline)
    {
        EXPECT_NO_THROW(serial.open("127.0.0.1", port));
        if(serial.isOpen())
            break;

        saw_failed_connect = saw_failed_connect || serial.errorStatus();
        std::this_thread::sleep_for(200ms);
    }

    delayed_server.join();
    if(server_exception)
        std::rethrow_exception(server_exception);

    ASSERT_TRUE(saw_failed_connect);
    ASSERT_TRUE(serial.isOpen());
    EXPECT_FALSE(serial.errorStatus());
    EXPECT_TRUE(SendAndWaitForEcho(serial, mutex, received, "modbus-online"));

    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, ReconnectsAfterFiveInterruptedConnections)
{
    LocalTcpServer server(LocalTcpServer::Mode::CloseOnDropCommand);
    CallbackAsyncSerial serial;

    std::mutex mutex;
    std::string received;
    serial.setCallback([&](const char* data, size_t len)
    {
        std::scoped_lock lock(mutex);
        received.append(data, len);
    });

    for(int reconnect_index = 0; reconnect_index < 5; ++reconnect_index)
    {
        ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
        ASSERT_TRUE(serial.isOpen()) << "Reconnect attempt " << reconnect_index;
        EXPECT_FALSE(serial.errorStatus());

        ASSERT_TRUE(SendAndWaitForEcho(serial, mutex, received, "cycle-" + std::to_string(reconnect_index)));

        EXPECT_NO_THROW(serial.writeString("drop"));
        ASSERT_TRUE(WaitUntil([&]() { return !serial.isOpen() && serial.errorStatus(); }))
            << "Connection did not close after drop command on cycle " << reconnect_index;
    }

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());
    EXPECT_FALSE(serial.errorStatus());
    EXPECT_TRUE(SendAndWaitForEcho(serial, mutex, received, "final-reconnect"));

    EXPECT_NO_THROW(serial.close());
}

TEST(AsyncSerialTcp, ReopenWhileConnectedDoesNotThrow)
{
    LocalTcpServer server(LocalTcpServer::Mode::Echo);
    CallbackAsyncSerial serial;

    ASSERT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    ASSERT_TRUE(serial.isOpen());

    EXPECT_NO_THROW(serial.open("127.0.0.1", server.Port()));
    EXPECT_TRUE(serial.isOpen());
    EXPECT_FALSE(serial.errorStatus());

    EXPECT_NO_THROW(serial.close());
}


