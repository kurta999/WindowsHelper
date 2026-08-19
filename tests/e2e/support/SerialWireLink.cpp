#include "support/SerialWireLink.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace e2e
{
std::string SerialDeviceName(const std::string& port)
{
    const bool numeric = !port.empty() &&
        std::all_of(port.begin(), port.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
    if(!numeric)
        return port;

#ifdef _WIN32
    return "\\\\.\\COM" + port;
#else
    return "/dev/ttyUSB" + port;
#endif
}

std::optional<std::string> SerialPortFromEnvironment(const char* variable)
{
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if(_dupenv_s(&value, &size, variable) != 0 || value == nullptr)
        return std::nullopt;
    std::string result(value);
    std::free(value);
#else
    const char* raw = std::getenv(variable);
    if(raw == nullptr)
        return std::nullopt;
    std::string result(raw);
#endif
    if(result.empty())
        return std::nullopt;
    return result;
}

SerialWireLink::SerialWireLink(const std::string& device_name, unsigned baud_rate, IWireDevice& device) :
    m_device(device), m_serial(SerialDeviceName(device_name), baud_rate)
{
    m_writer = [this](std::span<const std::uint8_t> bytes)
    {
        m_serial.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };

    m_serial.setCallback([this](const char* data, size_t length)
    {
        m_device.OnBytesReceived(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data), length), m_writer);
    });

    m_device.OnConnected(m_writer);
}

SerialWireLink::~SerialWireLink()
{
    m_serial.clearCallback();
    try
    {
        m_serial.close();
    }
    catch(...)
    {
    }
    m_device.OnDisconnected();
}
}
