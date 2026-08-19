#pragma once

// Keeps a serial port connected, the way the application does.
//
// SerialPortBase constructs its transport on a worker thread but does not open
// it; opening and re-opening after a drop is the composition root's job (see
// ModbusEntryHandler::ModbusWorker). The end-to-end tests need the same
// supervision, so it lives here rather than being open-coded in every fixture.

#include "support/E2ESupport.hpp"

#include "SerialPortBase.hpp"

#include <thread>

namespace e2e
{
class SerialLinkSupervisor
{
public:
    explicit SerialLinkSupervisor(SerialPortBase& port) :
        m_port(port), m_thread([this](std::stop_token token) { Run(token); })
    {
    }

    SerialLinkSupervisor(const SerialLinkSupervisor&) = delete;
    SerialLinkSupervisor& operator=(const SerialLinkSupervisor&) = delete;

private:
    void Run(std::stop_token token)
    {
        while(!token.stop_requested())
        {
            if(m_port.IsInstanceInited() && !m_port.IsOpen())
                m_port.Open();
            std::this_thread::sleep_for(20ms);
        }
    }

    SerialPortBase& m_port;
    std::jthread m_thread;  /* Declared last: it must stop before the port reference goes away */
};
}
