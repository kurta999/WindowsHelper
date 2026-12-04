#include "pch_core.hpp"
#include "LenovoThermalMode.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"
#include <ostream>

#ifdef _WIN32
#include <windows.h>

namespace
{
/* Lenovo Process Management ("dispatcher"), newer models. */
constexpr wchar_t DISPATCHER_SERVICE[] = L"LenovoProcessManagement";
constexpr wchar_t DISPATCHER_KEY[] = L"SYSTEM\\CurrentControlSet\\Services\\LenovoProcessManagement\\Performance\\PowerSlider";
constexpr DWORD DISPATCHER_MIN_VERSION = 8192;

/* Lenovo Intelligent Thermal Solution service, older models. */
constexpr wchar_t LITSSVC_SERVICE[] = L"LITSSVC";
constexpr wchar_t LITSSVC_KEY[] = L"SYSTEM\\CurrentControlSet\\Services\\LITSSVC\\LNBITS\\IC\\MMC";
constexpr DWORD LITSSVC_AUTOMATIC = 2;  /* AutomaticModeSetting while in intelligent cooling */

bool ReadDword(const wchar_t* key, const wchar_t* name, DWORD& value)
{
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS;
}

// \brief Service control code for a mode, 0 if the backend has none
DWORD ControlCode(LenovoThermalMode::Backend backend, LenovoThermalMode::Mode mode)
{
    const bool dispatcher = backend == LenovoThermalMode::Backend::Dispatcher;
    switch(mode)
    {
        case LenovoThermalMode::ModeAuto: return dispatcher ? 163 : 135;
        case LenovoThermalMode::ModeBatterySaving: return dispatcher ? 164 : 146;
        case LenovoThermalMode::ModePerformance: return dispatcher ? 165 : 148;
        case LenovoThermalMode::ModeGeek: return 172;
        default: return 0;
    }
}

const wchar_t* ServiceName(LenovoThermalMode::Backend backend)
{
    return backend == LenovoThermalMode::Backend::Dispatcher ? DISPATCHER_SERVICE : LITSSVC_SERVICE;
}

// \brief Send a user-defined control code; returns the Win32 error, 0 on success
DWORD SendControl(const wchar_t* service_name, DWORD code)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if(manager == nullptr)
        return GetLastError();
    DWORD error = ERROR_SUCCESS;
    SC_HANDLE service = OpenServiceW(manager, service_name, SERVICE_USER_DEFINED_CONTROL | SERVICE_QUERY_STATUS);
    if(service == nullptr)
        error = GetLastError();
    else
    {
        SERVICE_STATUS status{};
        if(!ControlService(service, code, &status))
            error = GetLastError();
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return error;
}

bool IsServiceRunning(const wchar_t* service_name)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if(manager == nullptr)
        return false;
    bool running = false;
    if(SC_HANDLE service = OpenServiceW(manager, service_name, SERVICE_QUERY_STATUS))
    {
        SERVICE_STATUS status{};
        running = QueryServiceStatus(service, &status) && status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return running;
}
}
#endif

namespace
{
const char* ModeName(LenovoThermalMode::Mode mode)
{
    switch(mode)
    {
        case LenovoThermalMode::ModeAuto: return "Auto";
        case LenovoThermalMode::ModeBatterySaving: return "Battery saving";
        case LenovoThermalMode::ModePerformance: return "Performance";
        case LenovoThermalMode::ModeGeek: return "Geek";
        default: return "?";
    }
}
}

LenovoThermalMode::~LenovoThermalMode()
{
    RestoreOriginalMode();
}

bool LenovoThermalMode::IsValidMode(unsigned mode)
{
    return mode == ModeAuto || mode == ModeBatterySaving || mode == ModePerformance || mode == ModeGeek;
}

void LenovoThermalMode::RestoreOriginalMode()
{
    if(m_State != State::Unknown && m_OriginalMode != InvalidMode && m_Backend != Backend::Unsupported)
        SetMode(m_OriginalMode);
    m_State = State::Unknown;
}

void LenovoThermalMode::Detect()
{
    m_Backend = Backend::Unsupported;
#ifdef _WIN32
    DWORD version = 0;
    if(ReadDword(DISPATCHER_KEY, L"Version", version) && version >= DISPATCHER_MIN_VERSION && IsServiceRunning(DISPATCHER_SERVICE))
    {
        m_Backend = Backend::Dispatcher;
        LOG(LogLevel::Normal, "Thermal mode: using Lenovo Process Management service (PowerSlider version {})", version);
        return;
    }
    if(IsServiceRunning(LITSSVC_SERVICE))
    {
        m_Backend = Backend::Litssvc;
        LOG(LogLevel::Normal, "Thermal mode: using Lenovo ITS service (LITSSVC)");
        return;
    }
    LOG(LogLevel::Error, "Thermal mode: no running Lenovo thermal service (LenovoProcessManagement or LITSSVC) found. "
        "Make sure the Lenovo drivers or Lenovo Vantage are installed.");
#endif
}

LenovoThermalMode::Backend LenovoThermalMode::GetBackend()
{
    if(m_Backend == Backend::NotDetected)
        Detect();
    return m_Backend;
}

LenovoThermalMode::Mode LenovoThermalMode::GetMode()
{
#ifdef _WIN32
    DWORD value = 0;
    switch(GetBackend())
    {
        case Backend::Dispatcher:
        {
            DWORD capability = 0;
            ReadDword(DISPATCHER_KEY, L"ITS_FN_Capability", capability);
            if(!ReadDword(DISPATCHER_KEY, (capability & 0x10) ? L"ITS_CurrentSettingV" : L"ITS_CurrentSetting", value))
                return InvalidMode;
            break;
        }
        case Backend::Litssvc:
        {
            DWORD automatic = 0;
            if(ReadDword(LITSSVC_KEY, L"AutomaticModeSetting", automatic) && automatic == LITSSVC_AUTOMATIC)
                return ModeAuto;
            if(!ReadDword(LITSSVC_KEY, L"CurrentSetting", value))
                return InvalidMode;
            break;
        }
        default:
            return InvalidMode;
    }
    return IsValidMode(value) ? static_cast<Mode>(value) : InvalidMode;
#else
    return InvalidMode;
#endif
}

bool LenovoThermalMode::SetMode(Mode mode [[maybe_unused]])
{
#ifdef _WIN32
    const Backend backend = GetBackend();
    const DWORD code = ControlCode(backend, mode);
    if(backend == Backend::Unsupported || code == 0)
        return false;
    if(const DWORD error = SendControl(ServiceName(backend), code); error != ERROR_SUCCESS)
    {
        LOG(LogLevel::Error, "Thermal mode: cannot switch to {} (control code {}, error {}){}", ModeName(mode), code, error,
            error == ERROR_ACCESS_DENIED ? ". Try running WindowsHelper as administrator." : "");
        return false;
    }
    return true;
#else
    return false;
#endif
}

void LenovoThermalMode::Process(uint32_t idle_time)
{
    if(!is_enabled)
    {
        /* Switched off in the settings: hand the mode back. */
        RestoreOriginalMode();
        return;
    }
    if(GetBackend() == Backend::Unsupported)
        return;

    const State wanted = idle_time >= timeout * 1000 ? State::Idle : State::Active;
    if(wanted == m_State)
        return;  /* Switch only on transitions, so Fn+Q keeps working within a state. */

    if(m_OriginalMode == InvalidMode)
    {
        m_OriginalMode = GetMode();
        if(m_OriginalMode == InvalidMode)
        {
            LOG(LogLevel::Error, "Thermal mode: cannot read the current mode, switching disabled");
            m_Backend = Backend::Unsupported;
            return;
        }
    }

    const Mode target = wanted == State::Idle ? idle_mode : active_mode;
    if(!SetMode(target))
    {
        m_Backend = Backend::Unsupported;  /* One error is enough; stop retrying. */
        return;
    }
    m_State = wanted;
    if(wanted == State::Idle)
        LOG(LogLevel::Verbose, "Thermal mode: idle for {} s, mode {}", idle_time / 1000, ModeName(target));
    else
        LOG(LogLevel::Verbose, "Thermal mode: active, mode {}", ModeName(target));
}

void LenovoThermalMode::LoadSettings(SettingsReader& reader)
{
    /* Optional so a settings.ini written before this feature existed still loads. */
    if(!reader.OptionalSection("LenovoThermalMode"))
        return;

    is_enabled = utils::stob(reader.Required("LenovoThermalMode", "Enable"));
    timeout = utils::stoi<uint32_t>(reader.Required("LenovoThermalMode", "Timeout"));
    const auto idle = utils::stoi<unsigned>(reader.Required("LenovoThermalMode", "IdleMode"));
    const auto active = utils::stoi<unsigned>(reader.Required("LenovoThermalMode", "ActiveMode"));
    idle_mode = IsValidMode(idle) ? static_cast<Mode>(idle) : ModeBatterySaving;
    active_mode = IsValidMode(active) ? static_cast<Mode>(active) : ModePerformance;
    if(!IsValidMode(idle) || !IsValidMode(active))
        LOG(LogLevel::Error, "Thermal mode: IdleMode and ActiveMode must be 0, 1, 3 or 4; using the defaults for invalid values");
    /* Apply the (possibly new) mode for the current state on the next tick. */
    m_State = State::Unknown;
}

void LenovoThermalMode::SaveSettings(std::ostream& out) const
{
    SettingsWriter(out, "LenovoThermalMode")
        .Comment("Switch the Lenovo thermal mode (Fn+Q) between two modes: IdleMode after Timeout seconds")
        .Comment("without input, ActiveMode while the notebook is used.")
        .Key("Enable", is_enabled)
        .Key("Timeout", timeout, "Seconds")
        .Comment("Modes: 0 Auto, 1 Battery saving, 3 Performance, 4 Geek (Geek only where Fn+Q offers it).")
        .Key("IdleMode", static_cast<int>(idle_mode))
        .Key("ActiveMode", static_cast<int>(active_mode))
        .Blank();
}
