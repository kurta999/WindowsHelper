#pragma once

// Attaches an IWireDevice to a real serial port.
//
// Used by the RTU tests, which need a genuine UART on both ends. The tests are
// skipped unless a virtual serial pair is configured, because CI machines have
// no such hardware; see tests/e2e/README.md.

#include "support/E2ESupport.hpp"

#include "utils/AsyncSerial.hpp"

#include <optional>
#include <string>

namespace e2e
{
class SerialWireLink
{
public:
    SerialWireLink(const std::string& device_name, unsigned baud_rate, IWireDevice& device);
    ~SerialWireLink();

    SerialWireLink(const SerialWireLink&) = delete;
    SerialWireLink& operator=(const SerialWireLink&) = delete;

    [[nodiscard]] bool IsOpen() const { return m_serial.isOpen(); }

private:
    IWireDevice& m_device;
    CallbackAsyncSerial m_serial;
    IWireDevice::Writer m_writer;
};

// !\brief Turns a COM port number or device path into the name AsyncSerial expects.
[[nodiscard]] std::string SerialDeviceName(const std::string& port);

// !\brief Reads a serial port name from the environment, if the test host provides one.
[[nodiscard]] std::optional<std::string> SerialPortFromEnvironment(const char* variable);
}
