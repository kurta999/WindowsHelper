#pragma once

#include "AppNotification.hpp"
#include "interface/ISettingsBinding.hpp"
#include "gui/StatusLabel.hpp"

#include <cstddef>
#include <cstdint>

class ICanEventSink;
class IClock;
class IModbusEventSink;
class Logger;
class wxStandardPaths;
class wxWindow;

struct BusPluginHost
{
    Logger& logger;
    void (*postNotification)(AppNotification);
};

struct PluginPage
{
    wxWindow* window;
    void (*tick)(wxWindow&);
    void (*resize)(wxWindow&, const wxSize&);
};

class BusPlugin
{
public:
    virtual ~BusPlugin() = default;
    virtual ISettingsBinding& GetSettings() = 0;
    virtual void Initialize() = 0;
    virtual gui::LinkStatus GetLinkStatus() const = 0;
};

enum class CanFileAction
{
    LoadTx, SaveTx, LoadRx, SaveRx, LoadMapping, SaveMapping
};

class CanPlugin : public BusPlugin
{
public:
    static constexpr auto EntryPoint = "WindowsHelperCreateCanPluginV1";
    using Factory = CanPlugin* (*)(const BusPluginHost&, IClock&, ICanEventSink&, bool);
    virtual PluginPage CreateSenderPage(wxWindow& parent, const wxSize& size) = 0;
    virtual PluginPage CreateDidPage(wxWindow& parent) = 0;
    virtual void RunFileAction(wxWindow& sender, CanFileAction action) = 0;
    virtual void SaveFiles() = 0;
    virtual void ReloadFiles(wxWindow* sender) = 0;
    virtual void UpdateTxCounter(wxWindow& sender, std::uint32_t id, std::size_t count) = 0;
};

class ModbusPlugin : public BusPlugin
{
public:
    static constexpr auto EntryPoint = "WindowsHelperCreateModbusPluginV1";
    using Factory = ModbusPlugin* (*)(const BusPluginHost&, IModbusEventSink&);
    virtual PluginPage CreatePage(wxWindow& parent, const wxSize& size) = 0;
    virtual void Start() = 0;
    virtual void Stop() = 0;
};

class MqttPlugin : public BusPlugin
{
public:
    static constexpr auto EntryPoint = "WindowsHelperCreateMqttPluginV1";
    using Factory = MqttPlugin* (*)(const BusPluginHost&);
    virtual PluginPage CreatePage(wxWindow& parent, const wxSize& size) = 0;
    virtual void Start() = 0;
    virtual void Stop() = 0;
};

class ProtocolServersPlugin : public BusPlugin
{
public:
    static constexpr auto EntryPoint = "WindowsHelperCreateProtocolServersPluginV1";
    using Factory = ProtocolServersPlugin* (*)(const BusPluginHost&, const wxStandardPaths&);
    virtual PluginPage CreatePage(wxWindow& parent, const wxSize& size) = 0;
    virtual void Start() = 0;
    virtual void Stop() = 0;
};
