#include "pch.hpp"
#include "plugins/BusPluginSupport.hpp"

namespace
{
class ModbusPluginImpl final : public ModbusPlugin
{
public:
    explicit ModbusPluginImpl(IModbusEventSink& events) : m_handler(m_loader, &events) {}

    ISettingsBinding& GetSettings() override { return m_handler; }
    void Initialize() override { m_handler.Init(); }
    gui::LinkStatus GetLinkStatus() const override { return gui::LinkStatusOf(m_handler.GetSerial()); }

    PluginPage CreatePage(wxWindow& parent, const wxSize& size) override
    {
        return MakePluginPage(new ModbusMasterPanel(&parent, m_handler, size));
    }

    void Start() override
    {
        m_handler.SetReady(true);
        m_handler.Start();
    }

    void Stop() override
    {
        m_handler.SetReady(false);
        m_handler.Shutdown();
    }

private:
    HybridModbusEntryLoader m_loader;
    ModbusEntryHandler m_handler;
};
}

WINDOWSHELPER_PLUGIN_EXPORT ModbusPlugin* WindowsHelperCreateModbusPluginV1(
    const BusPluginHost& host, IModbusEventSink& events)
{
    SetBusPluginHost(host);
    return new ModbusPluginImpl(events);
}
