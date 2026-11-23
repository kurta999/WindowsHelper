#include "pch.hpp"
#include "plugins/BusPluginSupport.hpp"

namespace
{
class CanPluginImpl final : public CanPlugin
{
public:
    CanPluginImpl(IClock& clock, ICanEventSink& events, bool didEnabled)
        : m_entries(m_txLoader, m_rxLoader, m_mappingLoader, m_port, clock, &events)
    {
        if(didEnabled)
            m_did = std::make_unique<DidHandler>(m_didLoader, m_didCacheLoader, &m_entries);
    }

    ~CanPluginImpl() override { m_port.DestroyWorkerThread(); }

    ISettingsBinding& GetSettings() override { return m_settings; }

    void Initialize() override
    {
        m_port.Init();
        m_entries.Init();
        if(m_did)
            m_did->Init();
    }

    gui::LinkStatus GetLinkStatus() const override { return gui::LinkStatusOf(m_port); }

    PluginPage CreateSenderPage(wxWindow& parent, const wxSize& size) override
    {
        return MakePluginPage(new CanPanel(&parent, m_entries, m_port, size));
    }

    PluginPage CreateDidPage(wxWindow& parent) override
    {
        return MakePluginPage(new DidPanel(static_cast<wxFrame*>(&parent), m_entries, *m_did));
    }

    void RunFileAction(wxWindow& sender, CanFileAction action) override
    {
        auto& panel = static_cast<CanPanel&>(sender);
        switch(action)
        {
        case CanFileAction::LoadTx: panel.LoadTxList(); break;
        case CanFileAction::SaveTx: panel.SaveTxList(); break;
        case CanFileAction::LoadRx: panel.LoadRxList(); break;
        case CanFileAction::SaveRx: panel.SaveRxList(); break;
        case CanFileAction::LoadMapping: panel.LoadMapping(); break;
        case CanFileAction::SaveMapping: panel.SaveMapping(); break;
        }
    }

    void SaveFiles() override
    {
        std::filesystem::path path = "TxList.xml";
        m_entries.SaveTxList(path);
        path = "RxList.xml";
        m_entries.SaveRxList(path);
        path = "FrameMapping.xml";
        m_entries.SaveMapping(path);
    }

    void ReloadFiles(wxWindow* sender) override
    {
        m_entries.LoadFiles();
        if(sender)
            static_cast<CanPanel*>(sender)->RefreshSubpanels();
    }

    void UpdateTxCounter(wxWindow& sender, std::uint32_t id, std::size_t count) override
    {
        auto& panel = static_cast<CanPanel&>(sender);
        panel.sender->can_grid_tx->UpdateTxCounter(id, count);
    }

private:
    XmlCanEntryLoader m_txLoader;
    XmlCanRxEntryLoader m_rxLoader;
    XmlCanMappingLoader m_mappingLoader;
    XmlDidLoader m_didLoader;
    XmlDidCacheLoader m_didCacheLoader;
    CanSerialPort m_port;
    CanEntryHandler m_entries;
    CanSenderSettings m_settings{m_port, m_entries};
    std::unique_ptr<DidHandler> m_did;
};
}

WINDOWSHELPER_PLUGIN_EXPORT CanPlugin* WindowsHelperCreateCanPluginV1(
    const BusPluginHost& host, IClock& clock, ICanEventSink& events, bool didEnabled)
{
    SetBusPluginHost(host);
    return new CanPluginImpl(clock, events, didEnabled);
}
