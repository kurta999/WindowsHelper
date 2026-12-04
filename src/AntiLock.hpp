#pragma once

#include "utils/CSingleton.hpp"
#include "interface/ISettingsBinding.hpp"
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>
#include "interface/IHotkeyHandler.hpp"
#include "interface/INotificationSink.hpp"

enum
{
    e_ANTILOCK_SCROLL = 1,
    e_ANTILOCK_NUM = 2,
    e_ANTILOCK_MOUSE = 4,
    e_ANTILOCK_ALL = e_ANTILOCK_SCROLL | e_ANTILOCK_NUM | e_ANTILOCK_MOUSE
};

// !\brief Keeps the workstation awake, on one global hotkey.
//
// Like PathSeparator, its outbound edges were already injected; the tray menu,
// the main page and the frame's tick are the three that used to look it up.
class IdlePowerSaver;
class LaptopKeyboardBacklight;
class LenovoThermalMode;

class AntiLock : public ISettingsBinding, public IHotkeyHandler
{
public:
    /* The two share one reading of how long the machine has been idle, which
       is why AntiLock is the one that drives the power saver. */
    explicit AntiLock(IdlePowerSaver& power_saver) : m_PowerSaver(power_saver) {}

    // IHotkeyHandler - this feature owns one global key.
    [[nodiscard]] std::string HotkeyBinding() const override { return toggle_key; }
    [[nodiscard]] std::string_view HotkeyOwner() const override { return "AntiLock"; }
    void OnHotkeyPressed() override;

    // !\brief Where the "AntiLock is now on/off" message goes.
    void SetNotificationSink(INotificationSink* sink) noexcept { m_Sink = sink; }

    // !\brief The notebook keyboard backlight that follows the same idle time.
    void SetKeyboardBacklight(LaptopKeyboardBacklight* backlight) noexcept { m_KeyboardBacklight = backlight; }
    // !\brief The Lenovo thermal mode (Fn+Q) that follows the same idle time.
    void SetThermalMode(LenovoThermalMode* thermal_mode) noexcept { m_ThermalMode = thermal_mode; }
    [[nodiscard]] bool IsHotkeyEnabled() const override { return is_enabled; }

    // ISettingsBinding - this subsystem owns its own block of settings.ini.
    [[nodiscard]] std::string_view SettingsSection() const override { return "AntiLock"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    AntiLock() = delete;
    ~AntiLock() = default;

    // !\brief Load exclusions to vector from string
    // \param input [in] Input string to parse
    void LoadExclusions(const std::string& input);

    // !\brief Generate writable string from exclusions
    std::string SaveExclusions() const;

	void LoadModes(const std::string& input);

	std::string SaveModes() const;

	// !\brief Toggle antilock
    void Toggle();

    // !\brief Process for antilock
    void Process();    
    
    // !\brief Process2 for antilock
    void ProcessPause();

    // !\brief Return last activity time
    uint32_t GetLastActivityTime() const { return m_LastActivityTime;  }
    
    // !\brief Is enabled?
    bool is_enabled = false;

    // !\brief Is enabled?
    bool is_suspended = false;

    // !\brief Antilock timeout [s]
    uint32_t timeout = 300;

	// !\brief Toggle key
	std::string toggle_key = "G15";

    std::string binded_wifi = "N/A";

    // !\brief Is screen saver enabled
    bool is_screensaver = false;

    // !\brief Excluded window list
    std::vector<std::string> exclusions;
private:
    IdlePowerSaver& m_PowerSaver;
    INotificationSink* m_Sink = nullptr;
    LaptopKeyboardBacklight* m_KeyboardBacklight = nullptr;
    LenovoThermalMode* m_ThermalMode = nullptr;

    // !\brief Check if current session active (user is logged in)
    // \return Is session active?
    bool IsSessionActive() const;

    // !\brief Simulate user activity
    void SimulateUserActivity();
    
    // !\brief Simulate user activity
    void StartScreenSaver() const;

    // !\brief Return true if the given window is in exclusion list
    // \param p [in] Window name to check
    bool IsAnExclusion(std::string_view p) const;

#ifdef _WIN32
    // !\brief Mouse step
    bool m_StepForward = false;

    // !\brief Last mouse step
    struct { long x = 0; long y = 0; } m_LastStep;
#endif

    // !\brief Ticks passed since last activity
    uint32_t m_LastActivityTime = 0;

    // !\brief Last execution time

    uint32_t m_LastExecution = 0;

    uint32_t m_ActivitySimulationStart = 0;

    bool m_IsAutomaticPause = false;

    uint32_t m_AutomaticPauseTick = 0;

	uint32_t m_RandomTimePause = 0;

    uint32_t m_RandomTimePauseDuration = 0;

    uint8_t m_Modes = e_ANTILOCK_SCROLL;

    std::vector<uint32_t> m_ExecutionList;
};
