#include "pch_core.hpp"
#include "AntiLock.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"
#include <ostream>
#include "IdlePowerSaver.hpp"
#include "LaptopKeyboardBacklight.hpp"
#include "LenovoThermalMode.hpp"

#ifdef _MSC_VER
#pragma comment(lib, "wlanapi.lib")
#endif

void AntiLock::LoadExclusions(const std::string& input)
{
    if(!input.empty())
    {
        boost::split(exclusions, input, [](char c) { return c == '|'; }, boost::algorithm::token_compress_on);
        for(const auto& excl : exclusions)
            LOG(LogLevel::Notification, "AntiLock exclusion: {}", excl);
    }
    is_suspended = true;
    LOG(LogLevel::Normal, "AntiLock suspended");

    const std::string wifi_name = utils::GetCurrentWifiSSID();
    LOG(LogLevel::Normal, "WiFi SSID: {}", wifi_name);
}

std::string AntiLock::SaveExclusions() const
{
    std::string result;
    for(const auto& x : exclusions)
    {
        if(!result.empty()) result += '|';
        result += x;
    }
    return result;
}

void AntiLock::LoadModes(const std::string& input)
{
    if(boost::icontains(input, "all"))
        m_Modes = e_ANTILOCK_ALL;
    else
    {
        m_Modes = 0;
        if(boost::icontains(input, "scroll")) m_Modes |= e_ANTILOCK_SCROLL;
        if(boost::icontains(input, "num"))    m_Modes |= e_ANTILOCK_NUM;
        if(boost::icontains(input, "mouse"))  m_Modes |= e_ANTILOCK_MOUSE;
    }
}

std::string AntiLock::SaveModes() const
{
    std::string ret;
    if(m_Modes & e_ANTILOCK_SCROLL) { if(!ret.empty()) ret += ", "; ret += "ScrollLock"; }
    if(m_Modes & e_ANTILOCK_NUM)    { if(!ret.empty()) ret += ", "; ret += "NumLock"; }
    if(m_Modes & e_ANTILOCK_MOUSE)  { if(!ret.empty()) ret += ", "; ret += "Mouse"; }
    return ret;
}

bool AntiLock::IsSessionActive() const
{
#ifdef _WIN32
    typedef BOOL(PASCAL* WTSQuerySessionInformation)(HANDLE hServer, DWORD SessionId, WTS_INFO_CLASS WTSInfoClass, LPTSTR* ppBuffer, DWORD* pBytesReturned);
    typedef void (PASCAL* WTSFreeMemory)(PVOID pMemory);

    WTSINFOEXW* pInfo = nullptr;
    WTS_INFO_CLASS wtsic = WTSSessionInfoEx;
    bool bRet = false;
    LPTSTR ppBuffer = nullptr;
    DWORD dwBytesReturned = 0;
    LONG dwFlags = 0;
    WTSQuerySessionInformation pWTSQuerySessionInformation = nullptr;
    WTSFreeMemory pWTSFreeMemory = nullptr;

    HMODULE hLib = LoadLibrary(L"wtsapi32.dll");
    if(!hLib)
        return false;

    pWTSQuerySessionInformation = reinterpret_cast<WTSQuerySessionInformation>(GetProcAddress(hLib, "WTSQuerySessionInformationW"));
    if(pWTSQuerySessionInformation)
    {
        pWTSFreeMemory = reinterpret_cast<WTSFreeMemory>(GetProcAddress(hLib, "WTSFreeMemory"));
        if(pWTSFreeMemory)
        {
            DWORD dwSessionID = WTSGetActiveConsoleSessionId();
            if(pWTSQuerySessionInformation(WTS_CURRENT_SERVER_HANDLE, dwSessionID, wtsic, &ppBuffer, &dwBytesReturned))
            {
                if(dwBytesReturned > 0)
                {
                    pInfo = reinterpret_cast<WTSINFOEXW*>(ppBuffer);
                    if(pInfo->Level == 1)
                        dwFlags = pInfo->Data.WTSInfoExLevel1.SessionFlags;
                    if(dwFlags == WTS_SESSIONSTATE_UNLOCK)
                        bRet = true;
                }
                pWTSFreeMemory(ppBuffer);
                ppBuffer = nullptr;
            }
        }
    }
    FreeLibrary(hLib);
    return bRet;
#else
    return true;
#endif
}

void AntiLock::SimulateUserActivity()
{
#ifdef _WIN32
    if(is_suspended)
        return;

    const std::string wifi_name = utils::GetCurrentWifiSSID();
    if (!binded_wifi.empty() && binded_wifi != "N/A")
    {
        if (wifi_name != binded_wifi)
        {
            LOG(LogLevel::Normal, "Current WiFi '{}' does not match the binded WiFi '{}'", wifi_name, binded_wifi);
            return;
        }
    }
#endif

    std::string log_string = "AntiLock executed: ";
#ifdef _WIN32
    if (m_Modes & e_ANTILOCK_MOUSE)
    {
        if (utils::random_mt(1, 20) == 2)
        {
            POINT pos;
            GetCursorPos(&pos);
            m_StepForward = !m_StepForward;
            if (m_StepForward)
            {
                m_LastStep.x = utils::random_mt(5, 300);
                m_LastStep.y = utils::random_mt(5, 300);

                pos.x += m_LastStep.x;
                pos.y += m_LastStep.y;
            }
            else
            {
                pos.x -= (m_LastStep.x - utils::random_mt(1, 50));
                pos.y -= (m_LastStep.y - utils::random_mt(1, 50));
            }

            SetCursorPos(pos.x, pos.y);
            ShowCursor(TRUE);

            log_string += "MOUSE, ";
        }
    }

    if (m_Modes & e_ANTILOCK_SCROLL)
    {
        if (utils::random_mt(1, 3) == 2)
        {
            INPUT input = { 0 };
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = VK_SCROLL;
            input.ki.dwFlags = 0; // 0 = press
            SendInput(1, &input, sizeof(INPUT));
            input.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(1, &input, sizeof(INPUT));

            log_string += "VK_SCROLL, ";
        }
    }

    if (m_Modes & e_ANTILOCK_NUM)
    {
        if (utils::random_mt(1, 5) == 2)
        {
            INPUT input = { 0 };
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = VK_NUMLOCK;
            input.ki.dwFlags = 0; // 0 = press
            SendInput(1, &input, sizeof(INPUT));
            input.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(1, &input, sizeof(INPUT));

            log_string += "VK_NUMLOCK, ";
        }
    }
#else

#endif
    if(is_screensaver)
        StartScreenSaver();
    LOG(LogLevel::Normal, "{}", log_string);
}

void AntiLock::StartScreenSaver() const
{
#ifdef _WIN32
    static constexpr std::array<std::string_view, 3> screensavers = { "PhotoScreensaver", "Mystify", "Ribbons" };
    const int idx = utils::random_mt<int>(0, static_cast<int>(screensavers.size()) - 1);
    const std::string path = std::format("C:\\Windows\\System32\\{}.scr", screensavers[idx]);

    /* "/s" is the screensaver's run-fullscreen switch, so it belongs in
       lpParameters. Passing it as lpDirectory opened the settings dialog. */
    ShellExecuteA(nullptr, nullptr, path.c_str(), "/s", nullptr, SW_SHOWNORMAL);
#else

#endif
}

bool AntiLock::IsAnExclusion(std::string_view p) const
{
    return std::ranges::any_of(exclusions, [p](const std::string& excl)
    {
        return !excl.empty() && p.find(excl) != std::string_view::npos;
    });
}


void AntiLock::OnHotkeyPressed()
{
    Toggle();
}

void AntiLock::Toggle()
{
    is_suspended = !is_suspended;
    if(m_Sink)
        m_Sink->PostNotification(AntiLockToggledNotification{!is_suspended});
}

void AntiLock::Process()
{
    //LOG(LogLevel::Normal, "first");
	if(is_enabled || m_PowerSaver.is_enabled || (m_KeyboardBacklight && m_KeyboardBacklight->is_enabled) ||
        (m_ThermalMode && m_ThermalMode->is_enabled))
	{
#ifdef _WIN32
		LASTINPUTINFO linput_info;
		linput_info.cbSize = sizeof(LASTINPUTINFO);
		linput_info.dwTime = 0;
        //LOG(LogLevel::Normal, "after is_enabled");
		if(GetLastInputInfo(&linput_info) != 0)
		{
            //LOG(LogLevel::Normal, "GetLastInputInfo");
            m_LastActivityTime = utils::GetTickCount() - linput_info.dwTime;
            m_PowerSaver.Process(m_LastActivityTime);
            if(m_KeyboardBacklight)
                m_KeyboardBacklight->Process(m_LastActivityTime);
            if(m_ThermalMode)
                m_ThermalMode->Process(m_LastActivityTime);
			if(m_LastActivityTime > (timeout * 1000) && is_enabled)
			{
                //LOG(LogLevel::Normal, "m_LastActivityTime > (timeout * 1000)");
                HWND foreground = GetForegroundWindow();
                if(foreground)
                {
                    //LOG(LogLevel::Normal, "foreground");
                    std::array<char, 256> window_title{};
                    if(GetWindowTextA(foreground, window_title.data(), static_cast<int>(window_title.size())))
                    {
                        //LOG(LogLevel::Normal, "GetWindowTextA");
                        if(!IsAnExclusion(window_title.data()))
                        {
                            //LOG(LogLevel::Normal, "IsAnExclusion");
                            if(IsSessionActive() && !m_IsAutomaticPause)
                            {
                                //LOG(LogLevel::Normal, "IsSessionActive");
                                if(utils::GetTickCount() - m_LastExecution > timeout * 1000)
                                {
									//LOG(LogLevel::Normal, "utils::GetTickCount() - m_LastExecution > 1000");
									m_LastExecution = utils::GetTickCount();
									SimulateUserActivity();
									m_ExecutionList.push_back(m_LastExecution);
								}
                            }
                        }
                    }
                }
			}
            else
            {
                m_LastExecution = 0;
            }
		}
#endif
	}
}

void AntiLock::ProcessPause()
{
    if (is_enabled)
    {
        if (m_LastExecution != 0 && m_ActivitySimulationStart == 0)
        {
            m_ActivitySimulationStart = utils::GetTickCount();

            m_RandomTimePause = utils::random_mt(45, 90) * 1000 * 60;
            m_RandomTimePauseDuration = utils::random_mt(10, 20) *  1000 * 60;
            LOG(LogLevel::Normal, "AntiLock: Activity simulation started, pause: {} min, duration: {} min", m_RandomTimePause / 1000 / 60, m_RandomTimePauseDuration / 1000 / 60);
        }
        else if (!m_ExecutionList.empty() && utils::GetTickCount() - m_ExecutionList.back() > timeout * 1000 * 3 && m_ActivitySimulationStart != 0 && !m_IsAutomaticPause) /* Simulation interrupted - break */
        {
            m_ActivitySimulationStart = 0;
            m_ExecutionList.clear();
            LOG(LogLevel::Normal, "AntiLock: Activity simulation ended");
        }

        if (m_ActivitySimulationStart != 0 && !m_IsAutomaticPause)
        {
            if (utils::GetTickCount() - m_ActivitySimulationStart > m_RandomTimePause)
            {
                m_IsAutomaticPause = true;
                m_AutomaticPauseTick = utils::GetTickCount();
                LOG(LogLevel::Normal, "AntiLock: Automatic pause started");
            }
        }

        if (m_IsAutomaticPause && utils::GetTickCount() - m_AutomaticPauseTick > m_RandomTimePauseDuration)
        {
            m_IsAutomaticPause = false;
            m_ActivitySimulationStart = 0;
            m_LastExecution = 0;
            m_AutomaticPauseTick = 0;
            LOG(LogLevel::Normal, "AntiLock: Automatic pause finished");
        }
    }
}

void AntiLock::LoadSettings(SettingsReader& reader)
{
    /* Optional so a settings.ini written before this feature existed still loads. */
    if(!reader.OptionalSection("AntiLock"))
        return;

    is_enabled = utils::stob(reader.Required("AntiLock", "Enable"));
    timeout = utils::stoi<uint32_t>(reader.Required("AntiLock", "Timeout"));
    LoadModes(reader.Required("AntiLock", "Mode"));
    toggle_key = reader.Required("AntiLock", "ToggleKey");
    is_screensaver = utils::stob(reader.Required("AntiLock", "StartScreenSaver"));
    LoadExclusions(reader.Required("AntiLock", "Exclusions"));
    binded_wifi = reader.Required("AntiLock", "BindToWifi");
}

void AntiLock::SaveSettings(std::ostream& out) const
{
    SettingsWriter(out, "AntiLock")
        .Key("Enable", is_enabled)
        .Key("Timeout", timeout, "Seconds")
        .Key("Mode", SaveModes())
        .Key("ToggleKey", toggle_key)
        .Key("StartScreenSaver", is_screensaver)
        .Key("Exclusions", SaveExclusions())
        .Key("BindToWifi", binded_wifi)
        .Blank();
}
