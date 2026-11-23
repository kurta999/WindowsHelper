#include "ModbusSlaveService.hpp"
#include "ModbusSlave.hpp"
#include "ModbusProtocol.hpp"

#include <utility>
#include <boost/asio.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace modbus
{
namespace
{
namespace asio = boost::asio;
using asio::ip::tcp;
using Error = boost::system::error_code;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr unsigned MaxClients = 32;

void Check(const Error& error, const std::string& operation)
{
    if(error)
        throw std::runtime_error(operation + ": " + error.message());
}
}

class SlaveService::Runtime
{
    class Connection : public std::enable_shared_from_this<Connection>
    {
    public:
        Connection(Runtime& runtime, tcp::socket socket)
            : m_runtime(runtime), m_socket(std::move(socket)), m_timeout(m_socket.get_executor()) {}

        void ReadHeader()
        {
            m_timeout.expires_after(60s);
            m_timeout.async_wait([self = shared_from_this()](const Error& error)
            {
                if(!error)
                    self->Close();
            });
            asio::async_read(m_socket, asio::buffer(m_frame.data(), kMbapHeaderSize),
                [self = shared_from_this()](const Error& error, std::size_t)
                {
                    if(error)
                        return self->Close();
                    const auto size = TcpSlaveFrameSize(self->m_frame);
                    if(size == 0)
                        return self->Close();
                    self->ReadBody(size);
                });
        }

        void Close(bool cancel_timeout = true)
        {
            if(!m_socket.is_open())
                return;
            Error ignored;
            m_socket.close(ignored);
            --m_runtime.m_clients;
            m_runtime.m_connections.erase(this);
            if(cancel_timeout)
                m_timeout.cancel();
        }

    private:
        void ReadBody(std::size_t size)
        {
            asio::async_read(m_socket, asio::buffer(m_frame.data() + kMbapHeaderSize, size - kMbapHeaderSize),
                [self = shared_from_this(), size](const Error& error, std::size_t)
                {
                    if(error)
                        return self->Close();
                    self->m_reply = self->m_runtime.m_slave.ReplyTcp({self->m_frame.data(), size});
                    if(self->m_reply.empty())
                        return self->Close();
                    asio::async_write(self->m_socket, asio::buffer(self->m_reply),
                        [self](const Error& write_error, std::size_t)
                        {
                            if(write_error)
                                return self->Close();
                            self->ReadHeader();
                        });
                });
        }

        Runtime& m_runtime;
        tcp::socket m_socket;
        asio::steady_timer m_timeout;
        std::array<std::uint8_t, 260> m_frame{};
        std::vector<std::uint8_t> m_reply;
    };

public:
    explicit Runtime(Slave& slave) : m_slave(slave) {}

    void Start(const SlaveOptions& options)
    {
        if(!options.tcp && !options.rtu)
            throw std::invalid_argument("Enable at least one Modbus transport.");
        if(options.tcp)
            OpenTcp(options);
        if(options.rtu)
            OpenSerial(options);
        if(options.tcp)
            Accept();
        if(options.rtu)
            ReadSerial();
        m_running = true;
        m_worker = std::jthread([this]
        {
            try
            {
                m_io.run();
            }
            catch(const std::exception& error)
            {
                Fail(error.what());
            }
            Close();
            m_running = false;
        });
    }

    ~Runtime()
    {
        m_io.stop();
        if(m_worker.joinable())
            m_worker.join();
    }

    SlaveStatus Status() const
    {
        const std::scoped_lock lock(m_statusMutex);
        return {m_running, m_port, m_clients, m_error};
    }

private:
    void OpenTcp(const SlaveOptions& options)
    {
        Error error;
        const auto address = asio::ip::make_address(options.address, error);
        Check(error, "Invalid Modbus bind address");
        const tcp::endpoint endpoint(address, options.port);
        m_acceptor.open(endpoint.protocol(), error);
        Check(error, "Could not open the Modbus TCP socket");
#ifdef _WIN32
        using ExclusiveBind = asio::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>;
        m_acceptor.set_option(ExclusiveBind(true), error);
#else
        m_acceptor.set_option(tcp::acceptor::reuse_address(true), error);
#endif
        Check(error, "Could not configure the Modbus TCP socket");
        m_acceptor.bind(endpoint, error);
        Check(error, "Could not bind the Modbus TCP listener");
        m_acceptor.listen(asio::socket_base::max_listen_connections, error);
        Check(error, "Could not listen for Modbus TCP clients");
        m_port = m_acceptor.local_endpoint().port();
    }

    void Accept()
    {
        m_acceptor.async_accept([this](const Error& error, tcp::socket socket)
        {
            if(error)
                return Fail("Modbus TCP accept failed: " + error.message());
            if(m_clients < MaxClients)
            {
                auto connection = std::make_shared<Connection>(*this, std::move(socket));
                m_connections.emplace(connection.get(), connection);
                ++m_clients;
                connection->ReadHeader();
            }
            Accept();
        });
    }

    void OpenSerial(const SlaveOptions& options)
    {
        if(options.serial_device.empty() || options.baud == 0 ||
            (options.stop_bits != 1 && options.stop_bits != 2))
            throw std::invalid_argument("Enter a serial device, a baud rate and one or two stop bits.");
        Error error;
        m_serial.open(options.serial_device, error);
        Check(error, "Could not open serial device " + options.serial_device);
        using Port = asio::serial_port;
        m_serial.set_option(Port::baud_rate(options.baud), error);
        Check(error, "Could not set the serial baud rate");
        m_serial.set_option(Port::character_size(8), error);
        Check(error, "Could not set the serial character size");
        const auto parity = options.parity == SerialParity::Even ? Port::parity::even :
            (options.parity == SerialParity::Odd ? Port::parity::odd : Port::parity::none);
        m_serial.set_option(Port::parity(parity), error);
        Check(error, "Could not set the serial parity");
        m_serial.set_option(Port::stop_bits(options.stop_bits == 2 ? Port::stop_bits::two : Port::stop_bits::one), error);
        Check(error, "Could not set the serial stop bits");
        m_serial.set_option(Port::flow_control(Port::flow_control::none), error);
        Check(error, "Could not disable serial flow control");
        const unsigned bits = 9 + options.stop_bits + (parity == Port::parity::none ? 0 : 1);
        if(options.baud <= 19200)
        {
            m_interCharacterGap = std::chrono::microseconds((1500000u * bits + options.baud - 1) / options.baud);
            m_frameGap = std::chrono::microseconds((3500000u * bits + options.baud - 1) / options.baud);
        }
    }

    void ReadSerial()
    {
        m_serial.async_read_some(asio::buffer(m_serialRead),
            [this](const Error& error, std::size_t size)
            {
                if(error)
                    return Fail("Modbus RTU read failed: " + error.message());
                const auto now = Clock::now();
                if(!m_serialFrame.empty() || m_discardSerialFrame)
                {
                    const auto gap = now - m_lastSerialRead;
                    if(gap >= m_frameGap)
                        FinishSerialFrame();
                    else if(gap > m_interCharacterGap)
                        m_discardSerialFrame = true;
                }
                if(m_serialFrame.size() + size > MaxRtuSlaveFrameSize)
                    m_discardSerialFrame = true;
                if(!m_discardSerialFrame)
                    m_serialFrame.insert(m_serialFrame.end(), m_serialRead.begin(), m_serialRead.begin() + size);
                m_lastSerialRead = now;
                m_serialGap.expires_at(now + m_frameGap);
                m_serialGap.async_wait([this](const Error& timer_error)
                {
                    if(!timer_error)
                        FinishSerialFrame();
                });
                ReadSerial();
            });
    }

    void FinishSerialFrame()
    {
        if(!m_discardSerialFrame && m_serialReply.empty())
        {
            m_serialReply = m_slave.ReplyRtu(m_serialFrame);
            if(!m_serialReply.empty())
            {
                asio::async_write(m_serial, asio::buffer(m_serialReply),
                    [this](const Error& error, std::size_t)
                    {
                        m_serialReply.clear();
                        if(error)
                            Fail("Modbus RTU write failed: " + error.message());
                    });
            }
        }
        m_serialFrame.clear();
        m_discardSerialFrame = false;
    }

    void Fail(std::string error)
    {
        const std::scoped_lock lock(m_statusMutex);
        m_error = std::move(error);
        m_io.stop();
    }

    void Close()
    {
        Error ignored;
        m_acceptor.close(ignored);
        m_serial.close(ignored);
        while(!m_connections.empty())
        {
            const auto connection = m_connections.begin()->second;
            connection->Close(false);
        }
    }

    Slave& m_slave;
    std::atomic<bool> m_running{false};
    std::atomic<unsigned> m_clients{0};
    std::uint16_t m_port = 0;
    mutable std::mutex m_statusMutex;
    std::string m_error;
    Clock::time_point m_lastSerialRead;
    std::chrono::microseconds m_interCharacterGap = 750us;
    std::chrono::microseconds m_frameGap = 1750us;
    bool m_discardSerialFrame = false;
    std::array<std::uint8_t, MaxRtuSlaveFrameSize> m_serialRead{};
    std::vector<std::uint8_t> m_serialFrame;
    std::vector<std::uint8_t> m_serialReply;
    std::map<Connection*, std::shared_ptr<Connection>> m_connections;
    asio::io_context m_io;
    tcp::acceptor m_acceptor{m_io};
    asio::serial_port m_serial{m_io};
    asio::steady_timer m_serialGap{m_io};
    std::jthread m_worker;
};

SlaveService::SlaveService(Slave& slave) : m_slave(slave) {}
SlaveService::~SlaveService() = default;

void SlaveService::Start(const SlaveOptions& options)
{
    if(m_runtime && m_runtime->Status().running)
        return;
    Stop();
    auto runtime = std::make_unique<Runtime>(m_slave);
    runtime->Start(options);
    m_runtime = std::move(runtime);
}

void SlaveService::Stop()
{
    m_runtime.reset();
}

SlaveStatus SlaveService::Status() const
{
    return m_runtime ? m_runtime->Status() : SlaveStatus{};
}
}
