#include "support/E2ESupport.hpp"

#include <array>
#include <string>

namespace e2e
{
namespace
{
constexpr auto POLL_INTERVAL = 2ms;
}

bool WaitUntil(const std::function<bool()>& predicate, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while(std::chrono::steady_clock::now() < deadline)
    {
        if(predicate())
            return true;
        std::this_thread::sleep_for(POLL_INTERVAL);
    }
    return predicate();
}

std::string ToHex(std::span<const std::uint8_t> bytes)
{
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(bytes.size() * 3);
    for(const auto byte : bytes)
    {
        if(!result.empty())
            result.push_back(' ');
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0F]);
    }
    return result;
}

TcpWireServer::TcpWireServer(IWireDevice& device) :
    m_device(device),
    m_acceptor(m_io, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), 0))
{
    m_port = m_acceptor.local_endpoint().port();

    boost::system::error_code ec;
    m_acceptor.non_blocking(true, ec);
    if(ec)
        throw boost::system::system_error(ec);

    m_thread = std::thread([this]() { Run(); });
}

TcpWireServer::~TcpWireServer()
{
    m_running = false;
    boost::system::error_code ec;
    m_acceptor.close(ec);
    if(m_thread.joinable())
        m_thread.join();
}

void TcpWireServer::DropConnection()
{
    m_dropRequested = true;
}

void TcpWireServer::Run()
{
    while(m_running)
    {
        boost::asio::ip::tcp::socket socket(m_io);
        boost::system::error_code ec;
        m_acceptor.accept(socket, ec);
        if(ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
        {
            std::this_thread::sleep_for(POLL_INTERVAL);
            continue;
        }
        if(ec)
            break;

        ++m_acceptedConnections;
        m_connected = true;
        ServeClient(socket);
        m_connected = false;
        m_device.OnDisconnected();
    }
}

void TcpWireServer::ServeClient(boost::asio::ip::tcp::socket& socket)
{
    boost::system::error_code ec;
    socket.non_blocking(true, ec);
    socket.set_option(boost::asio::ip::tcp::no_delay(true), ec);

    const IWireDevice::Writer writer = [&socket](std::span<const std::uint8_t> bytes)
    {
        if(bytes.empty())
            return;
        boost::system::error_code write_ec;
        // The socket is non-blocking, so a short write is possible on a busy
        // loopback. Spin until everything the device produced is on the wire.
        std::size_t written = 0;
        while(written < bytes.size())
        {
            const std::size_t chunk = socket.write_some(
                boost::asio::buffer(bytes.data() + written, bytes.size() - written), write_ec);
            if(write_ec == boost::asio::error::would_block || write_ec == boost::asio::error::try_again)
            {
                std::this_thread::sleep_for(POLL_INTERVAL);
                continue;
            }
            if(write_ec)
                return;
            written += chunk;
        }
    };

    m_device.OnConnected(writer);

    std::array<std::uint8_t, 1024> buffer{};
    while(m_running)
    {
        if(m_dropRequested.exchange(false))
            break;

        boost::system::error_code read_ec;
        const std::size_t read = socket.read_some(boost::asio::buffer(buffer), read_ec);
        if(read_ec == boost::asio::error::would_block || read_ec == boost::asio::error::try_again)
        {
            m_device.OnIdle(writer);
            std::this_thread::sleep_for(POLL_INTERVAL);
            continue;
        }
        if(read_ec)
            break;

        m_bytesReceived += read;
        m_device.OnBytesReceived(std::span<const std::uint8_t>(buffer.data(), read), writer);
        m_device.OnIdle(writer);
    }

    socket.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    socket.close(ec);
}
}
