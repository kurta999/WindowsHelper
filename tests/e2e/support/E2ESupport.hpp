#pragma once

// Shared scaffolding for the end-to-end tests.
//
// The end-to-end tests drive the production transports over a real TCP socket
// on the loopback interface. TcpWireServer is the far end of that socket: it
// stands in for the cable plus the piece of hardware behind it, and hands the
// raw byte stream to an IWireDevice that simulates the device itself.

#include <boost/asio.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace e2e
{
using namespace std::chrono_literals;

// !\brief Polls a predicate until it holds or the deadline passes.
// !\return The final value of the predicate
bool WaitUntil(const std::function<bool()>& predicate, std::chrono::milliseconds timeout = 5s);

// !\brief A directory that removes itself, for the cases that write files.
//
// The Modbus suite kept its own copy of this; anything that saves a recording
// needs one, so it lives here.
class ScopedTempDirectory
{
public:
    explicit ScopedTempDirectory(std::string_view prefix = "windowshelper-e2e-") :
        m_path(std::filesystem::temp_directory_path() /
            (std::string(prefix) +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    ScopedTempDirectory(const ScopedTempDirectory&) = delete;
    ScopedTempDirectory& operator=(const ScopedTempDirectory&) = delete;

    [[nodiscard]] std::filesystem::path File(const std::string& name) const { return m_path / name; }

private:
    std::filesystem::path m_path;
};

// !\brief A simulated device sitting at the far end of the wire.
class IWireDevice
{
public:
    // Bytes travelling from the device back to the host under test.
    using Writer = std::function<void(std::span<const std::uint8_t>)>;

    virtual ~IWireDevice() = default;

    // !\brief The host opened the connection.
    virtual void OnConnected(const Writer&) {}

    // !\brief The host sent bytes.
    virtual void OnBytesReceived(std::span<const std::uint8_t> bytes, const Writer& writer) = 0;

    // !\brief Called continuously while connected so devices can drive their own timers.
    virtual void OnIdle(const Writer&) {}

    // !\brief The host closed the connection.
    virtual void OnDisconnected() {}
};

// !\brief Accepts loopback TCP connections and pumps the byte stream through an IWireDevice.
class TcpWireServer
{
public:
    explicit TcpWireServer(IWireDevice& device);
    ~TcpWireServer();

    TcpWireServer(const TcpWireServer&) = delete;
    TcpWireServer& operator=(const TcpWireServer&) = delete;

    // !\brief Ephemeral port the server is listening on.
    [[nodiscard]] std::uint16_t Port() const { return m_port; }

    // !\brief Number of connections accepted so far.
    [[nodiscard]] std::size_t AcceptedConnections() const { return m_acceptedConnections.load(); }

    // !\brief Whether a client is connected right now.
    [[nodiscard]] bool IsConnected() const { return m_connected.load(); }

    // !\brief Total number of bytes the host has sent.
    [[nodiscard]] std::size_t BytesReceived() const { return m_bytesReceived.load(); }

    // !\brief Drops the current connection, simulating an unplugged cable.
    void DropConnection();

private:
    void Run();
    void ServeClient(boost::asio::ip::tcp::socket& socket);

    IWireDevice& m_device;
    boost::asio::io_context m_io;
    boost::asio::ip::tcp::acceptor m_acceptor;
    std::uint16_t m_port = 0;
    std::atomic_bool m_running{ true };
    std::atomic_bool m_dropRequested{ false };
    std::atomic_bool m_connected{ false };
    std::atomic_size_t m_acceptedConnections{ 0 };
    std::atomic_size_t m_bytesReceived{ 0 };
    std::thread m_thread;
};

// !\brief Formats bytes as space separated hex, for readable assertion failures.
[[nodiscard]] std::string ToHex(std::span<const std::uint8_t> bytes);
}
