#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace modbus
{
class Slave;

enum class SerialParity { None, Even, Odd };

struct SlaveOptions
{
    bool tcp = true;
    std::string address = "127.0.0.1";
    std::uint16_t port = 1502;
    bool rtu = false;
    std::string serial_device;
    unsigned baud = 19200;
    SerialParity parity = SerialParity::Even;
    unsigned stop_bits = 1;
};

struct SlaveStatus
{
    bool running = false;
    std::uint16_t tcp_port = 0;
    unsigned clients = 0;
    std::string error;
};

class SlaveService
{
public:
    explicit SlaveService(Slave& slave);
    ~SlaveService();
    SlaveService(const SlaveService&) = delete;
    SlaveService& operator=(const SlaveService&) = delete;

    // Start, Stop and Status are called by the owner thread.
    void Start(const SlaveOptions& options);
    void Stop();
    [[nodiscard]] SlaveStatus Status() const;

private:
    class Runtime;
    Slave& m_slave;
    std::unique_ptr<Runtime> m_runtime;
};
}
