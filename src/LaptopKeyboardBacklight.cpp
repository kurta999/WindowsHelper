#include "pch_core.hpp"
#include "LaptopKeyboardBacklight.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"
#include <algorithm>
#include <ostream>

#ifdef _WIN32
#include <windows.h>

namespace
{
/* Lenovo Energy Management driver (IdeaPad / Yoga / LOQ / Legion). The control
   codes and values match what Lenovo Vantage and Lenovo Legion Toolkit send. */
constexpr wchar_t ENERGY_DRIVER_PATH[] = L"\\\\.\\EnergyDrv";
constexpr DWORD IOCTL_ENERGY_KEYBOARD = 0x83102144;
constexpr DWORD ENERGY_KEYBOARD_CAPABILITY = 0x1;   /* (out >> 1) == 2: white backlight with levels, 3: also auto (ThinkBook) */
constexpr DWORD ENERGY_KEYBOARD_GET = 0x22;         /* out: 1 off, 3 low, 5 high, 7 auto */
constexpr DWORD ENERGY_KEYBOARD_SET = 0x23;         /* level goes to bits 16..17 */

/* ThinkPad Power Management driver. */
constexpr wchar_t THINKPAD_DRIVER_PATH[] = L"\\\\.\\IBMPmDrv";
constexpr DWORD IOCTL_THINKPAD_KEYBOARD_READ = 0x222680;
constexpr DWORD IOCTL_THINKPAD_KEYBOARD_WRITE = 0x222684;
constexpr DWORD THINKPAD_READY_MASK = 0x00050000;
constexpr DWORD THINKPAD_CUSTOM_MASK = 0x00200000;
constexpr DWORD THINKPAD_WRITE_MASK = 0x00000100;

class DriverHandle
{
public:
    explicit DriverHandle(const wchar_t* path)
        : m_handle(CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr))
    {
    }
    ~DriverHandle()
    {
        if(IsValid())
            CloseHandle(m_handle);
    }
    DriverHandle(const DriverHandle&) = delete;
    DriverHandle& operator=(const DriverHandle&) = delete;

    [[nodiscard]] bool IsValid() const { return m_handle != INVALID_HANDLE_VALUE; }

    // \brief Send one 32-bit value and receive one 32-bit value
    [[nodiscard]] bool Control(DWORD code, DWORD in, DWORD& out) const
    {
        DWORD returned = 0;
        out = 0;
        return DeviceIoControl(m_handle, code, &in, sizeof(in), &out, sizeof(out), &returned, nullptr) != FALSE;
    }

private:
    HANDLE m_handle;
};
}
#endif

namespace
{
const char* LevelName(LaptopKeyboardBacklight::Level level)
{
    switch(level)
    {
        case LaptopKeyboardBacklight::LevelOff: return "Off";
        case LaptopKeyboardBacklight::LevelLow: return "Low";
        case LaptopKeyboardBacklight::LevelHigh: return "High";
        case LaptopKeyboardBacklight::LevelAuto: return "Auto";
        default: return "?";
    }
}
}

LaptopKeyboardBacklight::~LaptopKeyboardBacklight()
{
    RestoreOriginalLevel();
}

void LaptopKeyboardBacklight::RestoreOriginalLevel()
{
    if(m_State != State::Unknown && m_OriginalLevel != InvalidLevel && m_Backend != Backend::Unsupported)
        SetLevel(m_OriginalLevel);
    m_State = State::Unknown;
}

void LaptopKeyboardBacklight::Detect()
{
#ifdef _WIN32
    {
        DriverHandle energy(ENERGY_DRIVER_PATH);
        DWORD out = 0;
        if(energy.IsValid() && energy.Control(IOCTL_ENERGY_KEYBOARD, ENERGY_KEYBOARD_CAPABILITY, out))
        {
            if((out >> 1) == 0x2 || (out >> 1) == 0x3)
            {
                m_Backend = Backend::LenovoEnergyDriver;
                LOG(LogLevel::Normal, "Keyboard backlight: using Lenovo Energy driver (capability 0x{:X})", out);
                return;
            }
            LOG(LogLevel::Normal, "Keyboard backlight: Lenovo Energy driver reports no white backlight (capability 0x{:X})", out);
        }
    }
    {
        DriverHandle thinkpad(THINKPAD_DRIVER_PATH);
        DWORD out = 0;
        if(thinkpad.IsValid() && thinkpad.Control(IOCTL_THINKPAD_KEYBOARD_READ, 0, out) && (out & THINKPAD_READY_MASK))
        {
            m_Backend = Backend::ThinkPadPmDriver;
            LOG(LogLevel::Normal, "Keyboard backlight: using ThinkPad PM driver");
            return;
        }
    }
    LOG(LogLevel::Error, "Keyboard backlight: no supported Lenovo backlight driver found (error {}). "
        "Make sure the Lenovo drivers are installed, or try running WindowsHelper as administrator.", GetLastError());
#endif
    m_Backend = Backend::Unsupported;
}

LaptopKeyboardBacklight::Backend LaptopKeyboardBacklight::GetBackend()
{
    if(m_Backend == Backend::NotDetected)
        Detect();
    return m_Backend;
}

LaptopKeyboardBacklight::Level LaptopKeyboardBacklight::GetLevel()
{
    switch(GetBackend())
    {
        case Backend::LenovoEnergyDriver: return ReadEnergy();
        case Backend::ThinkPadPmDriver: return ReadThinkPad();
        default: return InvalidLevel;
    }
}

bool LaptopKeyboardBacklight::SetLevel(Level level)
{
    level = std::min(level, LevelAuto);
    bool ok = false;
    switch(GetBackend())
    {
        case Backend::LenovoEnergyDriver: ok = WriteEnergy(level); break;
        case Backend::ThinkPadPmDriver: ok = WriteThinkPad(level); break;
        default: return false;
    }
    if(!ok)
        LOG(LogLevel::Error, "Keyboard backlight: failed to set level {}", level);
    return ok;
}

LaptopKeyboardBacklight::Level LaptopKeyboardBacklight::ReadEnergy()
{
#ifdef _WIN32
    DriverHandle energy(ENERGY_DRIVER_PATH);
    DWORD out = 0;
    if(!energy.IsValid() || !energy.Control(IOCTL_ENERGY_KEYBOARD, ENERGY_KEYBOARD_GET, out))
        return InvalidLevel;
    switch(out)
    {
        case 0x1: return LevelOff;
        case 0x3: return LevelLow;
        case 0x5: return LevelHigh;
        case 0x7: return LevelAuto;
        default: return InvalidLevel;
    }
#else
    return InvalidLevel;
#endif
}

bool LaptopKeyboardBacklight::WriteEnergy(Level level [[maybe_unused]])
{
#ifdef _WIN32
    DriverHandle energy(ENERGY_DRIVER_PATH);
    DWORD out = 0;
    return energy.IsValid() && energy.Control(IOCTL_ENERGY_KEYBOARD, ENERGY_KEYBOARD_SET | (static_cast<DWORD>(level) << 16), out);
#else
    return false;
#endif
}

LaptopKeyboardBacklight::Level LaptopKeyboardBacklight::ReadThinkPad()
{
#ifdef _WIN32
    DriverHandle thinkpad(THINKPAD_DRIVER_PATH);
    DWORD out = 0;
    if(!thinkpad.IsValid() || !thinkpad.Control(IOCTL_THINKPAD_KEYBOARD_READ, 0, out) || !(out & THINKPAD_READY_MASK))
        return InvalidLevel;
    return static_cast<Level>(std::min<DWORD>(out & 0xF, LevelHigh));
#else
    return InvalidLevel;
#endif
}

bool LaptopKeyboardBacklight::WriteThinkPad(Level level [[maybe_unused]])
{
#ifdef _WIN32
    DriverHandle thinkpad(THINKPAD_DRIVER_PATH);
    DWORD current = 0;
    if(!thinkpad.IsValid() || !thinkpad.Control(IOCTL_THINKPAD_KEYBOARD_READ, 0, current) || !(current & THINKPAD_READY_MASK))
        return false;

    const DWORD value = ((current & THINKPAD_CUSTOM_MASK) ? THINKPAD_WRITE_MASK : 0) | (current & 0xF0) | std::min(level, LevelHigh);
    DWORD out = 0;
    return thinkpad.Control(IOCTL_THINKPAD_KEYBOARD_WRITE, value, out);
#else
    return false;
#endif
}

void LaptopKeyboardBacklight::Process(uint32_t idle_time)
{
    if(!is_enabled)
    {
        /* Switched off in the settings: hand the light back. */
        RestoreOriginalLevel();
        return;
    }
    if(GetBackend() == Backend::Unsupported)
        return;

    const State wanted = idle_time >= timeout * 1000 ? State::Idle : State::Active;
    if(wanted == m_State)
        return;  /* Write only on transitions, so Fn+Space keeps working within a state. */

    if(m_OriginalLevel == InvalidLevel)
    {
        m_OriginalLevel = GetLevel();
        if(m_OriginalLevel == InvalidLevel)
        {
            LOG(LogLevel::Error, "Keyboard backlight: cannot read the current level, switching disabled");
            m_Backend = Backend::Unsupported;
            return;
        }
    }

    const Level target = wanted == State::Idle ? idle_level : active_level;
    if(!SetLevel(target))
    {
        m_Backend = Backend::Unsupported;
        return;
    }
    m_State = wanted;
    if(wanted == State::Idle)
        LOG(LogLevel::Verbose, "Keyboard backlight: idle for {} s, level {}", idle_time / 1000, LevelName(target));
    else
        LOG(LogLevel::Verbose, "Keyboard backlight: active, level {}", LevelName(target));
}

void LaptopKeyboardBacklight::LoadSettings(SettingsReader& reader)
{
    /* Optional so a settings.ini written before this feature existed still loads. */
    if(!reader.OptionalSection("KeyboardBacklight"))
        return;

    is_enabled = utils::stob(reader.Required("KeyboardBacklight", "Enable"));
    timeout = utils::stoi<uint32_t>(reader.Required("KeyboardBacklight", "Timeout"));
    idle_level = std::min<Level>(utils::stoi<uint8_t>(reader.Required("KeyboardBacklight", "IdleLevel")), LevelAuto);
    active_level = std::min<Level>(utils::stoi<uint8_t>(reader.Required("KeyboardBacklight", "ActiveLevel")), LevelAuto);
    /* Apply the (possibly new) level for the current state on the next tick. */
    m_State = State::Unknown;
}

void LaptopKeyboardBacklight::SaveSettings(std::ostream& out) const
{
    SettingsWriter(out, "KeyboardBacklight")
        .Comment("Switch the notebook keyboard backlight between two levels (Lenovo): IdleLevel after Timeout seconds")
        .Comment("without input, ActiveLevel while the notebook is used.")
        .Key("Enable", is_enabled)
        .Key("Timeout", timeout, "Seconds")
        .Comment("Levels: 0 Off, 1 Low, 2 High, 3 Auto (Auto only where Fn+Space offers it; ThinkPads stop at High).")
        .Key("IdleLevel", static_cast<int>(idle_level))
        .Key("ActiveLevel", static_cast<int>(active_level))
        .Blank();
}
