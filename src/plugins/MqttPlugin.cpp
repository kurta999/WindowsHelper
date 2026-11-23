#include "pch.hpp"
#include "plugins/BusPluginSupport.hpp"
#include "gui/MqttPanel.hpp"
#include "gui/MqttWorkspace.hpp"

namespace
{
class MqttPluginImpl final : public MqttPlugin
{
public:
    ISettingsBinding& GetSettings() override { return m_workspace; }
    void Initialize() override { m_workspace.Initialize(); }
    void Start() override { m_workspace.Start(); }
    void Stop() override { m_workspace.Stop(); }

    gui::LinkStatus GetLinkStatus() const override
    {
        switch(m_workspace.Status())
        {
        case mqtt::State::Online: return gui::LinkStatus::Ok;
        case mqtt::State::Connecting:
        case mqtt::State::Retrying: return gui::LinkStatus::Connecting;
        case mqtt::State::Error: return gui::LinkStatus::Error;
        default: return gui::LinkStatus::Disconnected;
        }
    }

    PluginPage CreatePage(wxWindow& parent, const wxSize& size) override
    {
        return MakePluginPage(new mqtt::Panel(&parent, m_workspace, size));
    }

private:
    mqtt::Workspace m_workspace;
};
}

WINDOWSHELPER_PLUGIN_EXPORT MqttPlugin* WindowsHelperCreateMqttPluginV1(const BusPluginHost& host)
{
    SetBusPluginHost(host);
    return new MqttPluginImpl;
}
