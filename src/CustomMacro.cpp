#include "pch_core.hpp"
#include "CustomMacro.hpp"
#include "interface/IMeasurementSink.hpp"
#include "interface/IScreenAutomation.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "MacroKeyFrame.hpp"

/* The macro engine: parsing a macro file into actions, watching the keypad
   stream, and running the actions a key is bound to.

   The action classes themselves live in MacroActions.cpp, the two scan-code
   tables in KeyScanCodes.cpp, and the ini binding in MacroSettings.cpp. This
   file was 1079 lines holding all four.
*/

std::string CustomMacro::ReservedKeyOwner(const std::string& key_code) const
{
    if(key_code == bring_to_foreground_key)
        return "BringToForeground";
    return m_Hotkeys ? std::string(m_Hotkeys->OwnerOfBinding(key_code)) : std::string{};
}

void CustomMacro::ParseMacroKeys(const std::string& key, std::string_view script, MacroAppProfile& profile, MacroFlags flags)
{
    if(const auto owner = ReservedKeyOwner(key); !owner.empty())
    {
        LOG(LogLevel::Warning, "Key \"{}\" is already assigned to {}!", key, owner);
        return;
    }

    while(!script.empty())
    {
        const auto start = script.find_first_not_of(" \t");
        if(start == std::string_view::npos)
            break;
        script.remove_prefix(start);
        if(script.front() == '#' || script.front() == ';')
            break;
        const auto matched = std::ranges::find_if(macro_keywords::kAll,
            [script](const auto& keyword) { return script.starts_with(keyword.token); });
        const auto end = script.find(']');
        if(matched == macro_keywords::kAll.end() || end == std::string_view::npos)
        {
            LOG(LogLevel::Error, "Error with config file macro formatting: {}", script);
            break;
        }

        const auto length = matched->token.size();
        std::string argument(script.substr(length, end - length));
        script.remove_prefix(end + 1);

        try
        {
            if(matched->create)
                profile.key_vec[key].push_back(matched->create(std::move(argument)));
            else
                profile.bind_name[key] = std::move(argument);
        }
        catch(const std::exception& e)
        {
            LOG(LogLevel::Error, "Invalid argument for {}: {}", matched->token, e.what());
        }
    }
    if(profile.key_vec.contains(key))
    {
        profile.flags[key] = flags;
        if(profile.bind_name[key].empty())
            profile.bind_name[key] = "Unknown macro";
    }
}

void CustomMacro::AddMacroProfile(std::unique_ptr<MacroAppProfile> profile)
{
    const std::lock_guard lock(m_macroMutex);
    macros.push_back(std::move(profile));
}

bool CustomMacro::AddAlarmBinding(const std::string& key, std::string_view script)
{
    const std::lock_guard lock(m_macroMutex);
    if(macros.empty())
        return false;
    ParseMacroKeys(key, script, *macros.front(), MacroFlags::Alarm);
    return true;
}

std::optional<std::string> CustomMacro::GlobalBindingName(const std::string& key) const
{
    const std::lock_guard lock(m_macroMutex);
    if(!macros.empty() && macros.front()->key_vec.contains(key))
    {
        const auto name = macros.front()->bind_name.find(key);
        return name == macros.front()->bind_name.end() ? "Unknown macro" : name->second;
    }
    return std::nullopt;
}
namespace
{
/* One row per modifier, in the order they are appended to the key string.
   This was two four-arm else-if chains, and the chains had two consequences
   nothing wrote down:

     - a second modifier on the same side was dropped, so LCTRL+LSHIFT held
       together produced "LSHIFT" and a binding naming both could never fire;
     - one modifier from each side was appended with no separator between them,
       so LSHIFT+RSHIFT produced "LSHIFTRSHIFT", which is not a key name
       anything can bind.

   The order within each side - shift, alt, gui, ctrl - and left before right
   is the order the chains appended in, and key strings are order sensitive. */
constexpr std::pair<bool macro_key_frame::Frame::*, std::string_view> kModifierNames[] = {
    { &macro_key_frame::Frame::lshift, "LSHIFT" },
    { &macro_key_frame::Frame::lalt,   "LALT" },
    { &macro_key_frame::Frame::lgui,   "LGUI" },
    { &macro_key_frame::Frame::lctrl,  "LCTRL" },
    { &macro_key_frame::Frame::rshift, "RSHIFT" },
    { &macro_key_frame::Frame::ralt,   "RALT" },
    { &macro_key_frame::Frame::rgui,   "RGUI" },
    { &macro_key_frame::Frame::rctrl,  "RCTRL" },
};

// !\brief Append `token` to `keys`, inserting the separator when one is due.
void AppendKeyToken(std::string& keys, std::string_view token)
{
    if(!keys.empty() && keys.back() != '+')
        keys += '+';
    keys += token;
}
}

void CustomMacro::SimulateKeypress(const std::string& key, bool directly_execute_alarm)
{
    /* A simulated press is already a whole key, so it does not go through the
       accumulator - which also stops it destroying a keypad combination that
       happens to be half-built. It used to assign pressed_keys, run under the
       lock, and clear. */
    const std::string alarm_key = ExecuteKeypresses(key, directly_execute_alarm);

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

    /* The accumulator is shared - the keypad's serial thread and the Corsair
       HID thread both arrive here - so building it up is a critical section.
       Running what it names is not, and used to be inside the same one: a macro
       can hold DELAY[3000] and a CreateProcess, so a keypress from one device
       waited on a macro started from the other. The lock now covers the
       accumulation and hands out a snapshot.

       nullopt means there is nothing to run, which is what the early exits below
       used to say by returning an empty alarm key. An empty *string* still runs,
       because that is what the old code did when no scan code matched. */
    const std::optional<std::string> keys_to_run = [&]() -> std::optional<std::string>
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
            return std::nullopt;
        }

        const auto& k = parsed.frame;
        if(macro_key_frame::IsAllReleased(k))
        {
            pressed_keys.clear();
            return std::nullopt;
        }

        if(!pressed_keys.empty() && pressed_keys[pressed_keys.length() - 1] != '+')
            pressed_keys += '+';

        if(advanced_key_binding)
        {
            /* stop when only modifier keys are pressed */
            if(std::ranges::all_of(k.keys, [](std::uint8_t key) { return key == 0; }))
                return std::nullopt;
        }

        for(const auto& [flag, name] : kModifierNames)
        {
            if(k.*flag)
                AppendKeyToken(pressed_keys, name);
        }

        /* One addon key, not k.keys.size() of them: 700+ macros per
           application is enough and nothing has asked for more. This was a
           for(int i = 0; i != 1; i++) loop, which said the same thing by
           running exactly once. */
        const auto key_str = hid_scan_codes.find(k.keys[0]);
        if(key_str != hid_scan_codes.end())
            AppendKeyToken(pressed_keys, key_str->second);
        return pressed_keys;
    }();

    if(!keys_to_run)
        return;

    const std::string alarm_key = ExecuteKeypresses(*keys_to_run);
    if(!alarm_key.empty() && m_AlarmHandler)
        m_AlarmHandler(alarm_key);
}

uint16_t CustomMacro::GetKeyScanCode(const std::string& str)
{
    if(str == "CTRL" || str == "ALT" || str == "SHIFT" || str == "GUI")
        return GetKeyScanCode("L" + str);
    auto it = scan_codes.find(str);
    return it != scan_codes.end() ? static_cast<uint16_t>(it->second) : uint16_t{0xFFFF};
}

std::string CustomMacro::GetKeyStringFromScanCode(int scancode)
{
    auto it = std::ranges::find_if(scan_codes, [scancode](const auto& pair) { return pair.second == scancode; });
    return it != scan_codes.end() ? it->first : "INVALID";
}

std::string CustomMacro::ExecuteKeypresses(const std::string& keys, bool directly_execute_alarm)
{
    if(m_Hotkeys && m_Hotkeys->Dispatch(keys))
        return {};

#ifdef _WIN32
    std::array<char, 256> window_title{};
    if(HWND foreground = GetForegroundWindow())
        GetWindowTextA(foreground, window_title.data(), static_cast<int>(window_title.size()));
    const std::string_view title{ window_title.data() };
#else
    const std::string title = m_Context.screen ? m_Context.screen->ForegroundWindowTitle() : std::string{};
#endif

    std::vector<std::shared_ptr<IKey>> actions;
    bool toggle_foreground;
    {
        const std::lock_guard lock(m_macroMutex);
        toggle_foreground = keys == bring_to_foreground_key;
        if(!toggle_foreground && !macros.empty())
        {
            const auto app = use_per_app_macro ? std::ranges::find_if(macros, [title](const auto& profile)
            {
                return profile->app_name.size() > 2 && title.find(profile->app_name) != std::string_view::npos;
            }) : macros.end();
            // A foreground profile claims the key even when it has no binding.
            const auto& profile = app != macros.end() ? **app : *macros.front();
            if(const auto entry = profile.key_vec.find(keys); entry != profile.key_vec.end())
            {
                const auto flag = profile.flags.find(keys);
                if(app == macros.end() && !directly_execute_alarm && flag != profile.flags.end() &&
                    flag->second == MacroFlags::Alarm)
                    return keys;
                actions = entry->second;
            }
        }
    }

    if(toggle_foreground)
        ExecuteForegroundKeypress();
    // The snapshot keeps an in-flight macro alive across reloads and GUI edits.
    for(const auto& action : actions)
        action->Execute(m_Context);
    return {};
}

void CustomMacro::ExecuteForegroundKeypress()
{
    /* Showing or hiding the window is the application's business, not the macro
       engine's; the composition root supplies the action. */
    if(m_ForegroundToggle)
        m_ForegroundToggle();
}
