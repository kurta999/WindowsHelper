#pragma once

#include "interface/ISettingsBinding.hpp"
#include <cstdint>
#include <iosfwd>
#include <string_view>

// !\brief Switches the Lenovo thermal mode (the one Fn+Q cycles through,
// "Intelligent Cooling") between two modes: IdleMode once the machine has sat
// idle for Timeout seconds, and ActiveMode while it is being used. It switches
// only on those transitions, so Fn+Q still works within a state.
//
// Lenovo's own services do the switching; they accept user-defined service
// control codes from interactive users, so no elevation is needed:
//  - LenovoProcessManagement ("dispatcher") when its PowerSlider Version >= 8192
//  - LITSSVC otherwise (e.g. ThinkBook 16 G7 ARP)
//
// AntiLock drives it, because they share one idle-time measurement.
class LenovoThermalMode : public ISettingsBinding
{
public:
    enum class Backend : uint8_t
    {
        NotDetected,
        Unsupported,
        Dispatcher,
        Litssvc,
    };

    // !\brief Thermal mode, numbered as Lenovo stores it in the registry.
    using Mode = uint8_t;
    static constexpr Mode ModeAuto = 0;           /* Intelligent cooling */
    static constexpr Mode ModeBatterySaving = 1;  /* Cool / quiet */
    static constexpr Mode ModePerformance = 3;
    static constexpr Mode ModeGeek = 4;           /* Some ThinkBooks, AC only */

    // ISettingsBinding - this subsystem owns its own block of settings.ini.
    [[nodiscard]] std::string_view SettingsSection() const override { return "LenovoThermalMode"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    LenovoThermalMode() = default;
    // !\brief Puts back the mode read when the feature first took control.
    ~LenovoThermalMode();

    // \brief Process for the idle/active mode switch
    // \param idle_time [in] Time since the last user input [ms]
    void Process(uint32_t idle_time);

    // \brief Current mode, or 0xFF if it cannot be read
    [[nodiscard]] Mode GetMode();

    // \brief Ask the Lenovo service to switch to the given mode
    // \return true if the service accepted the request
    bool SetMode(Mode mode);

    [[nodiscard]] Backend GetBackend();

    // \brief Is enabled?
    bool is_enabled = false;

    // \brief Required idle time before IdleMode is applied [s]
    uint32_t timeout = 300;

    // \brief Mode while idle: 0 Auto, 1 Battery saving, 3 Performance, 4 Geek
    Mode idle_mode = ModeBatterySaving;

    // \brief Mode while the notebook is used: 0 Auto, 1 Battery saving, 3 Performance, 4 Geek
    Mode active_mode = ModePerformance;

private:
    static constexpr Mode InvalidMode = 0xFF;

    enum class State : uint8_t { Unknown, Active, Idle };

    [[nodiscard]] static bool IsValidMode(unsigned mode);
    void Detect();
    void RestoreOriginalMode();

    Backend m_Backend = Backend::NotDetected;

    // \brief State whose mode was applied last; Unknown until the first Process
    //        call and again after the settings change, so the mode is re-applied
    State m_State = State::Unknown;

    // \brief Mode read when the feature first took control, restored on exit
    Mode m_OriginalMode = InvalidMode;
};
