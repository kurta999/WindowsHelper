#pragma once

#include <wx/panel.h>
#include <chrono>

namespace protocol_servers
{
class Workspace;
class ModbusPage;
class BrokerPage;

class Panel final : public wxPanel
{
public:
    Panel(wxWindow* parent, Workspace& workspace, const wxSize& size);
    void On10MsTimer();

private:
    ModbusPage* m_modbus;
    BrokerPage* m_broker;
    std::chrono::steady_clock::time_point m_nextRefresh{};
};
}
