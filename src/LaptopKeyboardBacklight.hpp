#pragma once

#include "interface/ISettingsBinding.hpp"
#include <cstdint>
#include <iosfwd>
#include <string_view>

// !\brief Switches the notebook's built-in keyboard backlight between two
// levels: IdleLevel once the machine has sat idle for Timeout seconds, and
// ActiveLevel while it is being used. It writes only on those transitions, so
// Fn+Space still works within a state.
//
// Lenovo exposes the white keyboard backlight through one of two kernel
// drivers, both installed with the regular Lenovo drivers (Vantage itself is
// not needed):
//  - \\.\EnergyDrv  - IdeaPad, Yoga, LOQ and Legion models with white backlight
//  - \\.\IBMPmDrv   - ThinkPad models
// The backend is detected on first use. RGB and per-key (Spectrum) Legion
// keyboards are driven over HID instead and are not handled here.
//
// AntiLock drives it, because the two share one idle-time measurement.
class LaptopKeyboardBacklight : public ISettingsBinding
{
public:
    enum class Backend : uint8_t
    {
        NotDetected,
        Unsupported,
        LenovoEnergyDriver,
        ThinkPadPmDriver,
    };

    // !\brief Backlight level the drivers understand: 0 off, 1 low/dim, 2 high/bright,
    //         3 automatic (Energy driver only, e.g. ThinkBook models whose Fn+Space
    //         cycles off/low/high/auto).
    using Level = uint8_t;
    static constexpr Level LevelOff = 0;
    static constexpr Level LevelLow = 1;
    static constexpr Level LevelHigh = 2;
    static constexpr Level LevelAuto = 3;

    // ISettingsBinding - this subsystem owns its own block of settings.ini.
    [[nodiscard]] std::string_view SettingsSection() const override { return "KeyboardBacklight"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    LaptopKeyboardBacklight() = default;
    // !\brief Puts back the level read when the feature first took control.
    ~LaptopKeyboardBacklight();

    // \brief Process for the idle/active backlight switch
    // \param idle_time [in] Time since the last user input [ms]
    void Process(uint32_t idle_time);

    // \brief Current backlight level, or nullopt-like 0xFF if it cannot be read
    [[nodiscard]] Level GetLevel();

    // \brief Set the backlight level
    // \return true on success
    bool SetLevel(Level level);

    [[nodiscard]] Backend GetBackend();

    // \brief Is enabled?
    bool is_enabled = false;

    // \brief Required idle time before IdleLevel is applied [s]
    uint32_t timeout = 30;

    // \brief Level while idle: 0 Off, 1 Low, 2 High, 3 Auto
    Level idle_level = LevelHigh;

    // \brief Level while the notebook is used: 0 Off, 1 Low, 2 High, 3 Auto
    Level active_level = LevelOff;

private:
    static constexpr Level InvalidLevel = 0xFF;

    enum class State : uint8_t { Unknown, Active, Idle };

    void Detect();
    void RestoreOriginalLevel();
    [[nodiscard]] Level ReadEnergy();
    [[nodiscard]] bool WriteEnergy(Level level);
    [[nodiscard]] Level ReadThinkPad();
    [[nodiscard]] bool WriteThinkPad(Level level);

    Backend m_Backend = Backend::NotDetected;

    // \brief State whose level was applied last; Unknown until the first Process
    //        call and again after the settings change, so the level is re-applied
    State m_State = State::Unknown;

    // \brief Level read when the feature first took control, restored on exit
    Level m_OriginalLevel = InvalidLevel;
};
