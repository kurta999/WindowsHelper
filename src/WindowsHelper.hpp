#pragma once

#include "CorsairLighting.hpp"
#include "RazerMouse.hpp"

#include "platform/ScreenAutomation.hpp"

#ifdef _WIN32
#include "resource.h"
#endif

#include <wx/wx.h>
#include "CustomMacro.hpp"
#include "HotkeyRegistry.hpp"
#include "gui/WxClipboard.hpp"
#include "CmdExecutor.hpp"
#include "Alarms.hpp"
#include "TimeTracker.hpp"
#include "TimeTrackerStorage.hpp"
#include "ScriptLauncher.hpp"
#include "automation/ScriptCommandResolver.hpp"
#include "automation/CommandTextResolver.hpp"
#include "interface/IAlarmEventSink.hpp"
#include "interface/IAlarmPrompt.hpp"
#include "interface/IBackupEventSink.hpp"
#include "interface/ICanEventSink.hpp"
#include "interface/IModbusEventSink.hpp"
#include "platform/StandardFileSystem.hpp"
#include "platform/SystemClock.hpp"
#include "platform/SystemCommandRunner.hpp"
#include "plugins/PanelPlugin.hpp"

// !\brief The time tracker's toggle key.
//
// It lives here rather than on TimeTracker because the action is "toggle the
// worktime on the time tracker panel", which is a window operation; the tracker
// itself stays free of the GUI.
class WorkingDays;
class CryptoPrice;
class PathSeparator;
class IdlePowerSaver;
class LaptopKeyboardBacklight;
class LenovoThermalMode;
class AntiLock;
class PrintScreenSaver;
class CorsairHid;
class DirectoryBackup;
class MyFrame;
class Settings;
class UsedPages;

class TimeTrackerHotkey : public IHotkeyHandler
{
public:
    [[nodiscard]] std::string HotkeyBinding() const override;
    [[nodiscard]] std::string_view HotkeyOwner() const override { return "TimeTracker"; }
    void OnHotkeyPressed() override;
    [[nodiscard]] bool HotkeyNeedsUiThread() const override { return true; }
};

// !\brief Releases the logger when the application object goes.
//
// Every other service is torn down inside MyApp::OnExit, which runs before the
// application object is destroyed - so a member of MyApp outlives all of them.
// "Logger must be destroyed last" used to be a comment above the last line of
// OnExit, held in place by nothing; it is the language's rule about member
// destruction order now.
//
// It cannot stop a resurrection: CSingleton::Get() constructs on demand, so
// anything that logs after this point silently gets a fresh logger with default
// settings. What it does guarantee is that nothing this application shuts down
// deliberately can be the thing that does it.
struct LoggerLifetime
{
    ~LoggerLifetime();
};

class MyApp : public wxApp, public ICanEventSink, public IBackupEventSink, public IModbusEventSink,
    public IAlarmEventSink, public IAlarmPrompt
{
public:
    bool OnInit() override;
    int OnExit() override;
    void OnUnhandledException() override;

    void OnCanFrameTransmitted(std::uint32_t frame_id, std::size_t count) override;
    void OnCanRecordingSaved(const std::filesystem::path& path, std::int64_t duration_ns) override;
    void OnBackupStarted() override;
    void OnBackupFinished(const BackupSummary& summary) override;
    void OnModbusRecordingSaved(const std::filesystem::path& path, std::int64_t duration_ns) override;
    void OnAlarmLoaded(const AlarmEntry& entry) override;
    void OnAlarmArmed(const std::string& name, std::chrono::seconds duration) override;
    void OnAlarmTriggered(const std::string& name) override;
    void OnAlarmMacroRequested(const std::string& trigger_key) override;
    std::string AskForDuration(bool pump_timer_once) override;

    /* First member, so it is destroyed last. Nothing may be declared above it. */
    LoggerLifetime m_LoggerLifetime;

    /* The macro engine, kept from the wiring pass. The alarm sinks below run
       long after it and used to look it up again on every alarm. */
    CustomMacro* m_Macros = nullptr;

    // !\brief Helper variable for logger to avoid crash when inserting log messages befor logger frame is created
    bool is_init_finished = false;

    XmlAlarmEntryLoader alarm_entry_loader;
    SystemClock clock;
    StandardFileSystem file_system;
    SystemCommandRunner command_runner;
    CommandTextResolver command_text_resolver;
    ScriptCommandResolver script_command_resolver;
    std::unique_ptr<CmdExecutor> cmd_executor;
    std::unique_ptr<AlarmEntryHandler> alarm_entry;
    std::unique_ptr<TimeTracker> time_tracker;
    std::unique_ptr<ScriptLauncher> script_launcher;
    std::unique_ptr<WorkingDays> working_days;
    std::unique_ptr<CryptoPrice> crypto_price;
    std::unique_ptr<PathSeparator> path_separator;
    /* Before anti_lock, which holds a reference to it. */
    std::unique_ptr<IdlePowerSaver> idle_power_saver;
    std::unique_ptr<LaptopKeyboardBacklight> keyboard_backlight;
    std::unique_ptr<LenovoThermalMode> thermal_mode;
    std::unique_ptr<AntiLock> anti_lock;
    std::unique_ptr<PrintScreenSaver> screenshots;
    std::unique_ptr<CorsairHid> corsair_hid;
    std::unique_ptr<corsair_lighting::Controller> corsair_lighting;
    std::unique_ptr<razer_mouse::Controller> razer_mouse;
    [[nodiscard]] MacroSettings& GetMacroSettings() const { return *m_MacroSettings; }
    std::unique_ptr<DirectoryBackup> directory_backup;

    [[nodiscard]] CanPlugin* GetCanPlugin() const { return m_CanPlugin.Get(); }
    [[nodiscard]] ModbusPlugin* GetModbusPlugin() const { return m_ModbusPlugin.Get(); }
    [[nodiscard]] MqttPlugin* GetMqttPlugin() const { return m_MqttPlugin.Get(); }
    [[nodiscard]] ProtocolServersPlugin* GetProtocolServersPlugin() const { return m_ProtocolServersPlugin.Get(); }

private:
    // !\brief Register every subsystem's settings block with Settings.
    void RegisterSettingsBindings(Settings& settings);
    void LoadPanelPlugins(Settings& settings, Logger& logger, UsedPages pages);

    // !\brief Fill the global hotkey chain.
    void RegisterHotkeyHandlers();

    // !\brief Hand the services that talk to the user their GUI ports.
    void ConnectGuiPorts(MyFrame& frame);

    /* The screen, as the macro engine's IScreenAutomation port. */

    platform::ScreenAutomation m_ScreenAutomation;

    WxClipboard m_Clipboard;

    HotkeyRegistry m_Hotkeys;
    TimeTrackerHotkey m_TimeTrackerHotkey;

    std::unique_ptr<MacroSettings> m_MacroSettings;
    PanelPlugin<CanPlugin> m_CanPlugin;
    PanelPlugin<ModbusPlugin> m_ModbusPlugin;
    PanelPlugin<MqttPlugin> m_MqttPlugin;
    PanelPlugin<ProtocolServersPlugin> m_ProtocolServersPlugin;
};

DECLARE_APP(MyApp);
