#include "pch.hpp"
#include "plugins/BusPluginSupport.hpp"
#include "gui/ProtocolServersPanel.hpp"
#include "gui/ProtocolServersWorkspace.hpp"

namespace
{
class ProtocolServersPluginImpl final : public ProtocolServersPlugin
{
public:
    explicit ProtocolServersPluginImpl(const wxStandardPaths& paths) : m_workspace(paths) {}
    ISettingsBinding& GetSettings() override { return m_workspace; }
    void Initialize() override { m_workspace.Initialize(); }
    void Start() override { m_workspace.Start(); }
    void Stop() override { m_workspace.Stop(); }

    gui::LinkStatus GetLinkStatus() const override
    {
        const auto modbus = m_workspace.modbus.Status();
        const auto broker = m_workspace.broker.Status();
        if(!modbus.error.empty() || !m_workspace.modbus_error.empty() || !m_workspace.broker_error.empty() ||
            broker.state == mqtt::BrokerState::Error)
            return gui::LinkStatus::Error;
        if(modbus.running || broker.state == mqtt::BrokerState::Running)
            return gui::LinkStatus::Ok;
        if(broker.state == mqtt::BrokerState::Starting)
            return gui::LinkStatus::Connecting;
        return gui::LinkStatus::Disconnected;
    }

    PluginPage CreatePage(wxWindow& parent, const wxSize& size) override
    {
        return MakePluginPage(new protocol_servers::Panel(&parent, m_workspace, size));
    }

private:
    protocol_servers::Workspace m_workspace;
};
}

WINDOWSHELPER_PLUGIN_EXPORT ProtocolServersPlugin* WindowsHelperCreateProtocolServersPluginV1(
    const BusPluginHost&, const wxStandardPaths& paths)
{
    return new ProtocolServersPluginImpl(paths);
}
