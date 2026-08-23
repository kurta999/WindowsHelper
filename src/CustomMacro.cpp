#include "pch_core.hpp"
#include "CustomMacro.hpp"
#include "interface/IMeasurementSink.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "MacroKeyFrame.hpp"

/* The macro engine: parsing a macro file into actions, watching the keypad
   stream, and running the actions a key is bound to.

   The action classes themselves live in MacroActions.cpp, the two scan-code
   tables in KeyScanCodes.cpp, and the ini binding in MacroSettings.cpp. This
   file was 1079 lines holding all four.
*/

bool CustomMacro::IsKeyReserved(const std::string& key_code) const
{
    if(key_code == bring_to_foreground_key)
    {
        LOG(LogLevel::Warning, "Key \"{}\" is already assigned to BringToForeground!", key_code);
        return true;
    }
    if(!m_Hotkeys)
        return false;

    const std::string_view owner = m_Hotkeys->OwnerOfBinding(key_code);
    if(owner.empty())
        return false;

    LOG(LogLevel::Warning, "Key \"{}\" is already assigned to {}!", key_code, owner);
    return true;
}

namespace
{
/* One row per macro keyword: the token that introduces it and how to build it.
   This used to be two arrays indexed by the same enum, kept in step by hand,
   with a nullptr hole where BIND_NAME sat. A new keyword is now one row, and
   the enum stopped being load-bearing. */
struct MacroKeyword
{
    std::string_view token;
    /* Null for BIND_NAME, which names the macro rather than adding an action. */
    std::unique_ptr<IKey> (*create)(std::string&&);
};

template<class T>
std::unique_ptr<IKey> MakeAction(std::string&& text)
{
    return std::make_unique<T>(std::move(text));
}

constexpr std::string_view kBindNameToken = "BIND_NAME[";

const std::array kMacroKeywords{
    MacroKeyword{ kBindNameToken,          nullptr },
    MacroKeyword{ "KEY_SEQ[",              &MakeAction<KeyCombination> },
    MacroKeyword{ "KEY_TYPE[",             &MakeAction<KeyText> },
    MacroKeyword{ "DELAY[",                &MakeAction<KeyDelay> },
    MacroKeyword{ "MOUSE_MOVE[",           &MakeAction<MouseMovement> },
    MacroKeyword{ "MOUSE_INTERPOLATE[",    &MakeAction<MouseInterpolate> },
    MacroKeyword{ "MOUSE_PRESS[",          &MakeAction<MousePress> },
    MacroKeyword{ "MOUSE_RELEASE[",        &MakeAction<MouseRelease> },
    MacroKeyword{ "MOUSE_CLICK[",          &MakeAction<MouseClick> },
    MacroKeyword{ "BASH[",                 &MakeAction<BashCommand> },
    MacroKeyword{ "CMD[",                  &MakeAction<CommandExecute> },
    MacroKeyword{ "CMD_XML[",              &MakeAction<CommandXml> },
    MacroKeyword{ "CMD_FG[",               &MakeAction<KeyBringAppToForeground> },
    MacroKeyword{ "CMD_IMG[",              &MakeAction<KeyFindImageOnScreen> },
};
}

void CustomMacro::ParseMacroKeys(size_t id, const std::string& key_code, std::string& str, std::unique_ptr<MacroAppProfile>& c, MacroFlags flags)
{
    if(IsKeyReserved(key_code))
        return;

    size_t pos = 1;
    while(pos < str.length() - 1)
    {
        const size_t first_end = str.find("]", pos + 1);
        const std::string head = str.substr(0, first_end);

        /* Exactly one keyword may introduce this element; two means the line is
           ambiguous and none means it is malformed. */
        const MacroKeyword* matched = nullptr;
        size_t matched_pos = std::string::npos;
        size_t match_count = 0;
        for(const MacroKeyword& keyword : kMacroKeywords)
        {
            const size_t found = head.find(keyword.token, pos - 1);
            if(found == std::string::npos)
                continue;
            matched = &keyword;
            matched_pos = found;
            ++match_count;
        }

        if(match_count != 1)
        {
            LOG(LogLevel::Error, "Error with config file macro formatting: {}", str);
            return;
        }

        pos = first_end;
        std::string sequence = utils::extract_string(str, matched_pos, first_end, matched->token.size());

        if(matched->token == kBindNameToken)
        {
            c->bind_name[key_code] = std::move(sequence);
            continue;
        }

        try
        {
            c->key_vec[key_code].push_back(matched->create(std::move(sequence)));
        }
        catch(const std::exception& e)
        {
            LOG(LogLevel::Error, "Invalid argument for {}: {}", matched->token, e.what());
        }
    }
    c->flags[key_code] = flags;

    if(c->bind_name[key_code].empty())
    {
        c->bind_name[key_code] = "Unknown macro"; /* wxTreeList won\'t show empty string as row */
        LOG(LogLevel::Warning, "Macro name for key {} missing. Giving it \'Unknown macro\', feel free to change it.", key_code);
    }
}
void CustomMacro::SimulateKeypress(const std::string& key, bool directly_execute_alarm)
{
    std::string alarm_key;
    {
        std::scoped_lock lock(executor_mtx);
        pressed_keys = key;
        alarm_key = ExecuteKeypresses(directly_execute_alarm);
        pressed_keys.clear();
    }

    if(!alarm_key.empty() && m_AlarmHandler)
        m_AlarmHandler(alarm_key);
}

void CustomMacro::ProcessReceivedData(std::string_view data)
{
    /* Everything here is bounded by data.size(): these bytes come off a serial
       port, so the length is whatever the read delivered. The buffer behind
       them is reused between frames, and reading past the frame used to pick up
       the tail of the previous one. See ADR-0003. */
    const auto log_buffer = [&data] {
        std::string hex;
        utils::ConvertHexBufferToString(data.data(), data.size(), hex);
        LOG(LogLevel::Verbose, "Full Data buffer: {}", hex);
    };

    if(macro_key_frame::IsMeasurementFrame(data))
    {
        if(m_Context.measurements)
            m_Context.measurements->HandleIncomingMeasurements(data.data(), data.size(), "SERIAL");
        return;
    }

    const auto parsed = macro_key_frame::Parse(data);
    if(parsed.error == macro_key_frame::ParseError::WrongLength)
    {
        LOG(LogLevel::Verbose, "Data received with invalid length! ({}), expected: {}",
            data.size(), macro_key_frame::frame_size);
        log_buffer();
        return;
    }

    /* pressed_keys is accumulated here and consumed by ExecuteKeypresses, which
       used to be the only place that locked. The keypad's serial thread and the
       Corsair HID thread both arrive here, so the two halves have to be one
       critical section rather than an unlocked build-up followed by a locked
       read. Taken after the measurement and length checks, which touch nothing
       shared, and released before any alarm is armed. */
    const std::string alarm_key = [&]() -> std::string
    {
        std::scoped_lock lock(executor_mtx);

        if(macro_key_frame::IsResetFrame(data)) /* in case of sudden STM32 reset */
        {
            LOG(LogLevel::Verbose, "Reset received");
            pressed_keys.clear();
        }

        if(parsed.error == macro_key_frame::ParseError::Crc)
        {
            LOG(LogLevel::Verbose, "CRC mismatch, received {:X} != {:X}",
                parsed.received_crc, parsed.computed_crc);
            log_buffer();
            return {};
        }

        const auto& k = parsed.frame;
        if(macro_key_frame::IsAllReleased(k))
        {
            pressed_keys.clear();
            return {};
        }

        if(!pressed_keys.empty() && pressed_keys[pressed_keys.length() - 1] != '+')
            pressed_keys += '+';

        if(advanced_key_binding)
        {
            /* stop when only modifier keys are pressed */
            if(std::ranges::all_of(k.keys, [](std::uint8_t key) { return key == 0; }))
                return {};
        }

        if(k.lshift)
            pressed_keys += "LSHIFT";
        else if(k.lalt)
            pressed_keys += "LALT";
        else if(k.lgui)
            pressed_keys += "LGUI";
        else if(k.lctrl)
            pressed_keys += "LCTRL";
        if(k.rshift)
            pressed_keys += "RSHIFT";
        else if(k.ralt)
            pressed_keys += "RALT";
        else if(k.rgui)
            pressed_keys += "RGUI";
        else if(k.rctrl)
            pressed_keys += "RCTRL";

        for(int i = 0; i != 1; i++) // TODO: k.keys.size()
        {   /* only 1 addon key supported for now — still allows 700+ macros per application */
            auto key_str = hid_scan_codes.find(k.keys[i]);
            if(key_str != hid_scan_codes.end())
            {
                if(!pressed_keys.empty() && pressed_keys[pressed_keys.length() - 1] != '+')
                    pressed_keys += '+';
                pressed_keys += key_str->second;
            }
        }
        return ExecuteKeypresses();
    }();

    if(!alarm_key.empty() && m_AlarmHandler)
        m_AlarmHandler(alarm_key);
}

uint16_t CustomMacro::GetKeyScanCode(const std::string& str)
{
    auto it = scan_codes.find(str);
    return it != scan_codes.end() ? static_cast<uint16_t>(it->second) : uint16_t{0xFFFF};
}

std::string CustomMacro::GetKeyStringFromScanCode(int scancode)
{
    auto it = std::ranges::find_if(scan_codes, [scancode](const auto& pair) { return pair.second == scancode; });
    return it != scan_codes.end() ? it->first : "INVALID";
}

std::string CustomMacro::ExecuteKeypresses(bool directly_execute_alarm)
{
    /* The caller holds executor_mtx: pressed_keys is built up by the caller and
       read here, so the lock has to span both. */

    /* Features get first refusal on the key. This used to be an if-chain naming
       six services; the chain is now a registry the composition root fills. */
    if(m_Hotkeys && m_Hotkeys->Dispatch(pressed_keys))
        return {};

    if(pressed_keys == bring_to_foreground_key)
    {
        ExecuteForegroundKeypress();
        return {};
    }

    /* Handed back for the caller to run once executor_mtx is released. Arming
       an alarm asks the user for a duration, which blocks on a modal dialog,
       and it reaches the alarm handler's own lock - neither belongs under this
       one. */
    std::string alarm_key;

    auto ExecuteGlobalMacro = [this, &directly_execute_alarm, &alarm_key]()
    {
        if(macros.empty())
            return;

        const auto it = macros[0]->key_vec.find(pressed_keys);
        if(it != macros[0]->key_vec.end())
        {
            if(macros[0]->flags[pressed_keys] == MacroFlags::Alarm && !directly_execute_alarm)
            {
                alarm_key = pressed_keys;
                return;
            }
            for(const auto& i : it->second)
                i->Execute(m_Context);
        }
    };

    if(use_per_app_macro)
    {
#ifdef _WIN32
        HWND foreground = GetForegroundWindow();
        if(foreground)
        {
            std::array<char, 256> window_title{};
            GetWindowTextA(foreground, window_title.data(), static_cast<int>(window_title.size()));
            std::string_view title{window_title.data()};
            bool app_found = false;
            for(auto& m : macros)
            {
                if(m->app_name.length() > 2 && title.find(m->app_name) != std::string_view::npos)
                {
                    const auto it = m->key_vec.find(pressed_keys);
                    if(it != m->key_vec.end())
                    {
                        for(const auto& i : it->second)
                            i->Execute(m_Context);
                    }
                    app_found = true;
                    break;
                }
            }
            if(!app_found)
                ExecuteGlobalMacro();
        }
        else
        {
            ExecuteGlobalMacro();
        }
#else
        ExecuteGlobalMacro();
#endif
    }
    else
    {
        ExecuteGlobalMacro();
    }

    return alarm_key;
}

void CustomMacro::ExecuteForegroundKeypress()
{
    /* Showing or hiding the window is the application's business, not the macro
       engine's; the composition root supplies the action. */
    if(m_ForegroundToggle)
        m_ForegroundToggle();
}
