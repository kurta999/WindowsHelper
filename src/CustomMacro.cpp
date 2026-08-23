#include "pch_core.hpp"
#include "CustomMacro.hpp"
#include "interface/IScreenAutomation.hpp"
#include "interface/IMeasurementSink.hpp"
#include "Logger.hpp"
#include "Utils.hpp"
#include "MacroKeyFrame.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"
#include <ostream>
#include "ScriptLauncher.hpp"
#include "interface/ICmdExecutor.hpp"
#include "utils/XmlDocument.hpp"
#include "utils/WindowsCommand.hpp"

// --- MouseButtonAction base ---

MouseButtonAction::MouseButtonAction(std::string&& str, std::string_view ini_prefix) : ini_prefix_(ini_prefix)
{
    uint16_t mouse_button = 0xFFFF;
#ifdef _WIN32
    if(str == "L" || str == "LEFT")
        mouse_button = MOUSEEVENTF_LEFTDOWN;
    else if(str == "R" || str == "RIGHT")
        mouse_button = MOUSEEVENTF_RIGHTDOWN;
    else if(str == "M" || str == "MIDDLE")
        mouse_button = MOUSEEVENTF_MIDDLEDOWN;
#else
    mouse_button = 0;
#endif
    if(mouse_button != 0xFFFF)
        key = mouse_button;
    else
        throw std::invalid_argument(std::format("Invalid mouse button input: {}", str));
}

std::string MouseButtonAction::ButtonToString(uint16_t key)
{
#ifdef _WIN32
    switch(key)
    {
    case MOUSEEVENTF_LEFTDOWN:   return "LEFT";
    case MOUSEEVENTF_RIGHTDOWN:  return "RIGHT";
    case MOUSEEVENTF_MIDDLEDOWN: return "MIDDLE";
    default: assert(0); return "INVALID";
    }
#else
    return "INVALID";
#endif
}

std::string MouseButtonAction::GenerateText(TextFormat fmt) const
{
    std::string text = ButtonToString(key);
    return fmt == TextFormat::Ini ? std::format(" {}[{}]", ini_prefix_, text) : text;
}

// --- MousePositionAction base ---

MousePositionAction::MousePositionAction(std::string&& str, std::string_view ini_prefix) : ini_prefix_(ini_prefix)
{

    /* Strip spaces first: taking the index before compacting the string left it
       pointing into the middle of the second number, and could run past the end. */
    boost::erase_all(str, " ");

    const size_t separator_pos = str.find(',');
    if(separator_pos != std::string::npos && separator_pos + 1 < str.size())
    {
        m_pos.x = utils::stoi<decltype(m_pos.x)>(str.substr(0, separator_pos));
        m_pos.y = utils::stoi<decltype(m_pos.y)>(str.substr(separator_pos + 1));
    }
    else
        throw std::invalid_argument(std::format("Invalid mouse position input: {}", str));
}

std::string MousePositionAction::GenerateText(TextFormat fmt) const
{
    return fmt == TextFormat::Ini
        ? std::format(" {}[{},{}]", ini_prefix_, m_pos.x, m_pos.y)
        : std::format("{},{}", m_pos.x, m_pos.y);
}

// --- StringCommand base ---

std::string StringCommand::GenerateText(TextFormat fmt) const
{
    return fmt == TextFormat::Ini ? std::format(" {}[{}]", ini_prefix_, cmd) : cmd;
}

// --- KeyText ---

void KeyText::Execute(const MacroContext& context)
{
#ifdef _WIN32
    for(char c : seq)
        TypeCharacter(static_cast<uint8_t>(c));
#else
    system(fmt::format("xte 'str {}'", seq).c_str());
#endif
}

std::string KeyText::GenerateText(TextFormat fmt) const
{
    return fmt == TextFormat::Ini ? std::format(" KEY_TYPE[{}]", seq) : seq;
}

#ifdef _WIN32
void KeyText::TypeCharacter(uint16_t character)
{
    int count = MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<const char*>(&character), 1, nullptr, 0);
    wchar_t wide_char;
    MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<const char*>(&character), 1, &wide_char, count);
    INPUT input = { 0 };
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = wide_char;
    input.ki.dwFlags = KEYEVENTF_UNICODE;
    if((wide_char & 0xFF00) == 0xE000)
        input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &input, sizeof(input));
    input.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
}
#endif

// --- KeyCombination ---

KeyCombination::KeyCombination(std::string&& str)
{
    boost::erase_all(str, " ");
    boost::char_separator<char> sep("+");
    boost::tokenizer<boost::char_separator<char>> tok(str, sep);
    for(const auto& token : tok) /* do not throw on invalid key! */
    {
        std::string key_code = token;
        uint16_t key = CustomMacro::Get()->GetKeyScanCode(key_code);
        if(key == 0xFFFF)
            LOG(LogLevel::Error, "Invalid key found in settings.ini: {}", key_code);
        seq.push_back(key);
    }
}

void KeyCombination::Execute(const MacroContext& context)
{
    for(uint16_t key : seq)
        PressReleaseKey(key);
    for(uint16_t key : seq)
        PressReleaseKey(key, false);
}

std::string KeyCombination::GenerateText(TextFormat fmt) const
{
    std::string text;
    for(uint16_t key : seq)
    {
        if(!text.empty()) text += '+';
        text += CustomMacro::Get()->GetKeyStringFromScanCode(key);
    }
    return fmt == TextFormat::Ini ? std::format(" KEY_SEQ[{}]", text) : text;
}

void KeyCombination::PressReleaseKey(uint16_t scancode, bool press)
{
#ifdef _WIN32
    INPUT input = { 0 };
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = scancode;
    input.ki.dwFlags = (press ? 0 : KEYEVENTF_KEYUP) | KEYEVENTF_SCANCODE;
    if((scancode & 0xFF00) == 0xE000)
        input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &input, sizeof(input));
#else

#endif
}

// --- KeyDelay ---

KeyDelay::KeyDelay(std::string&& str)
{

    /* Same ordering trap as MousePositionAction: compact before indexing. */
    boost::erase_all(str, " ");

    const size_t separator_pos = str.find('-');
    if(separator_pos != std::string::npos && separator_pos + 1 < str.size())
    {
        uint32_t delay_start = utils::stoi<uint32_t>(str.substr(0, separator_pos));
        uint32_t delay_end = utils::stoi<uint32_t>(str.substr(separator_pos + 1));
        delay = std::array<uint32_t, 2>{delay_start, delay_end};
    }
    else
    {
        delay = utils::stoi<uint32_t>(str);
    }
}

void KeyDelay::Execute(const MacroContext& context)
{
    std::visit([](auto&& arg)
        {
            using T = std::decay_t<decltype(arg)>;
            if constexpr(std::is_same_v<T, uint32_t>)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(arg));
            }
            else if constexpr(std::is_same_v<T, std::array<uint32_t, 2>>)
            {
                int ret = utils::random_mt(arg[0], arg[1]);
                std::this_thread::sleep_for(std::chrono::milliseconds(ret));
            }
            else
                static_assert(always_false_v<T>, "KeyDelay::Execute Bad visitor!");
        }, delay);
}

std::string KeyDelay::GenerateText(TextFormat fmt) const
{
    if(std::holds_alternative<uint32_t>(delay))
    {
        uint32_t d = std::get<uint32_t>(delay);
        return fmt == TextFormat::Ini ? std::format(" DELAY[{}]", d) : boost::lexical_cast<std::string>(d);
    }
    const auto& delays = std::get<std::array<uint32_t, 2>>(delay);
    return fmt == TextFormat::Ini
        ? std::format(" DELAY[{}-{}]", delays[0], delays[1])
        : boost::lexical_cast<std::string>(delays[0]) + "-" + boost::lexical_cast<std::string>(delays[1]);
}

// --- MouseMovement ---

void MouseMovement::Execute(const MacroContext& context)
{
#ifdef _WIN32
    POINT to_screen = m_pos;
    HWND hwnd = GetForegroundWindow();
    ClientToScreen(hwnd, &to_screen);
    ShowCursor(FALSE);
    SetCursorPos(to_screen.x, to_screen.y);
    ShowCursor(TRUE);
#else
    system(fmt::format("xte 'mousemove {} {}'", 0, 0).c_str());
#endif
}

// --- MouseInterpolate ---

void MouseInterpolate::Execute(const MacroContext& context)
{
#ifdef _WIN32
    POINT to_screen = m_pos;
    HWND hwnd = GetForegroundWindow();
    ClientToScreen(hwnd, &to_screen);

    POINT curr_pos;
    GetCursorPos(&curr_pos);

    const int steps = utils::random_mt(1000, 3000);
    ShowCursor(FALSE);
    for(int i = 0; i <= steps; i++)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int pos_x = static_cast<int>(std::round(std::lerp(static_cast<float>(curr_pos.x), static_cast<float>(to_screen.x), t)));
        const int pos_y = static_cast<int>(std::round(std::lerp(static_cast<float>(curr_pos.y), static_cast<float>(to_screen.y), t)));
        SetCursorPos(pos_x, pos_y);
        std::this_thread::sleep_for(std::chrono::nanoseconds(100));
    }
    ShowCursor(TRUE);
#else
    system(fmt::format("xte 'mousemove {} {}'", 0, 0).c_str());
#endif
}

// --- MousePress ---

void MousePress::Execute(const MacroContext& context)
{
    PressMouse(key);
}

void MousePress::PressMouse(uint16_t mouse_button)
{
#ifdef _WIN32
    INPUT input = { 0 };
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = mouse_button;
    SendInput(1, &input, sizeof(input));
#else

#endif
}

// --- MouseRelease ---

void MouseRelease::Execute(const MacroContext& context)
{
    ReleaseMouse(key);
}

void MouseRelease::ReleaseMouse(uint16_t mouse_button)
{
#ifdef _WIN32
    INPUT input = { 0 };
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = static_cast<DWORD>(mouse_button) << 1;
    SendInput(1, &input, sizeof(input));
#else

#endif
}

// --- MouseClick ---

void MouseClick::Execute(const MacroContext& context)
{
    PressReleaseMouse(key);
}

void MouseClick::PressReleaseMouse(uint16_t mouse_button)
{
#ifdef _WIN32
    INPUT input = { 0 };
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = mouse_button;
    SendInput(1, &input, sizeof(input));
    input.mi.dwFlags = mouse_button << (uint16_t)1;
    SendInput(1, &input, sizeof(input));
#else

#endif
}

// --- BashCommand ---

void BashCommand::Execute(const MacroContext& context)
{
#ifdef _WIN32
    std::wstring param(cmd.begin(), cmd.end());
    std::wstring command = L"/k " + param;
    ShellExecuteW(NULL, L"open", L"cmd", command.c_str(), NULL, SW_NORMAL);
#else

#endif
}

// --- CommandExecute ---

void CommandExecute::Execute(const MacroContext& context)
{
#ifdef _WIN32
    std::wstring param(cmd.begin(), cmd.end());
    std::wstring command = L"/k " + param;
    utils::ExecuteCmdWithoutWindow(command.c_str());
#else

#endif
}

// --- CommandXml ---

void CommandXml::Execute(const MacroContext& context)
{
    std::vector<std::string> params;
    boost::split(params, cmd, boost::is_any_of("+"));

    if(params.size() != 2)
    {
        LOG(LogLevel::Warning, "Invalid input: {}", cmd);
        return;
    }
    if(!context.command_executor)
    {
        LOG(LogLevel::Warning, "No command executor is wired up; cannot run {}", cmd);
        return;
    }
    context.command_executor->ExecuteByName(params[0], params[1]);
}

// --- KeyBringAppToForeground ---

KeyBringAppToForeground::KeyBringAppToForeground(std::string&& str)
{
    std::vector<std::string> params;
    boost::split(params, str, boost::is_any_of(","));
    if(params.size() == 2)
    {
        app = std::move(params[0]);
        title = std::move(params[1]);
    }
    else
        LOG(LogLevel::Warning, "Invalid input: {}", str);
}

void KeyBringAppToForeground::Execute(const MacroContext& context)
{
    if(context.screen)
        context.screen->BringWindowToForeground(app, title);
}

std::string KeyBringAppToForeground::GenerateText(TextFormat fmt) const
{
    return fmt == TextFormat::Ini ? std::format(" CMD_FG[{},{}]", app, title) : std::format("{},{}", app, title);
}

// --- KeyFindImageOnScreen ---

KeyFindImageOnScreen::KeyFindImageOnScreen(std::string&& str)
{
    std::vector<std::string> params;
    boost::split(params, str, boost::is_any_of(","));
    if(params.size() == 3)
    {
        image_path = std::move(params[0]);

        /* The catch left whichever offset had not been assigned at its default
           and carried on, so a malformed pair produced a half-applied offset.
           Both are read before either is stored. */
        const std::optional<int> x = utils::TryParse<int>(params[1]);
        const std::optional<int> y = utils::TryParse<int>(params[2]);
        if(x && y)
        {
            offset.x = *x;
            offset.y = *y;
        }
        else
            LOG(LogLevel::Warning, "Invalid offset, expected two numbers: {}", str);
    }
    else
        LOG(LogLevel::Warning, "Invalid input: {}", str);
}

void KeyFindImageOnScreen::Execute(const MacroContext& context)
{
    if(!context.screen)
        return;

    int x = 0, y = 0;
    if(context.screen->FindImageOnScreen(image_path.generic_string(), x, y))
        context.screen->MoveCursorAndClick(x, y);
    else
        LOG(LogLevel::Verbose, "Image isn't found on screen");
}

std::string KeyFindImageOnScreen::GenerateText(TextFormat fmt) const
{
    return fmt == TextFormat::Ini
        ? std::format(" CMD_IMG[{},{},{}]", image_path.generic_string(), offset.x, offset.y)
        : std::format("{},{},{}", image_path.generic_string(), offset.x, offset.y);
}

// --- CustomMacro ---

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

const std::unordered_map<std::string, int> CustomMacro::scan_codes =
{
            {"LCTRL",       0x1D},
            {"RCTRL",       0xE01D},
            {"LALT",        0x38},
            {"RALT",        0xE038},
            {"LSHIFT",      0x2A},
            {"RSHIFT",      0x36},
            {"BACKSPACE",   0xE},
            {"TAB",         0x0F},
            {"ENTER",       0x1C},
            {"ESC",         0x01},
            {"SPACE",       0x39},
            {"PAGEUP",      0xE049},
            {"PAGEDOWN",    0xE051},
            {"END",         0xE04F},
            {"HOME",        0xE047},
            {"PRINT",       0x0}, // TODO
            {"INSERT",      0xE052},
            {"DELETE",      0xE053},
            {"NUM_1",       0x4F},
            {"NUM_2",       0x50},
            {"NUM_3",       0x51},
            {"NUM_4",       0x4B},
            {"NUM_5",       0x4C},
            {"NUM_6",       0x4D},
            {"NUM_7",       0x47},
            {"NUM_8",       0x48},
            {"NUM_9",       0x49},
            {"NUM_0",       0x52},
            {"NUM_MUL",     0x37},
            {"NUM_DOT",     0x53},
            {"NUM_PLUS",    0x4E},
            {"NUM_MINUS",   0x4A},
            {"NUM_DIV",     0xE035},
            {"A",           0x1E},
            {"B",           0x30},
            {"C",           0x2E},
            {"D",           0x20},
            {"E",           0x12},
            {"F",           0x21},
            {"G",           0x22},
            {"H",           0x23},
            {"I",           0x17},
            {"J",           0x24},
            {"K",           0x25},
            {"L",           0x26},
            {"M",           0x32},
            {"N",           0x31},
            {"O",           0x18},
            {"P",           0x19},
            {"Q",           0x10},
            {"R",           0x13},
            {"S",           0x1F},
            {"T",           0x14},
            {"U",           0x16},
            {"V",           0x2F},
            {"W",           0x11},
            {"X",           0x2D},
            {"Y",           0x15},
            {"Z",           0x2C},
            {"1",           0x02},
            {"2",           0x03},
            {"F1",          0x3B},
            {"F2",          0x3C},
            {"F3",          0x3D},
            {"F4",          0x3E},
            {"F5",          0x3F},
            {"F6",          0x40},
            {"F7",          0x41},
            {"F8",          0x42},
            {"F9",          0x43},
            {"F10",         0x44},
            {"F11",         0x59},
            {"F12",         0x58},
            {"LEFT",        0xE04B},
            {"RIGHT",       0xE04D},
            {"UP",          0xE048},
            {"DOWN",        0xE050},
            {"AFTERBURNER", 0xFFFE},
};

const std::unordered_map<int, std::string> CustomMacro::hid_scan_codes =
{
        {0x04, "A"},
        {0x05, "B"},
        {0x06, "C"},
        {0x07, "D"},
        {0x08, "E"},
        {0x09, "F"},
        {0x0A, "G"},
        {0x0B, "H"},
        {0x0C, "I"},
        {0x0D, "J"},
        {0x0E, "K"},
        {0x0F, "L"},
        {0x10, "M"},
        {0x11, "N"},
        {0x12, "O"},
        {0x13, "P"},
        {0x14, "Q"},
        {0x15, "R"},
        {0x16, "S"},
        {0x17, "T"},
        {0x18, "U"},
        {0x19, "V"},
        {0x1A, "W"},
        {0x1B, "X"},
        {0x1C, "Y"},
        {0x1D, "Z"},
        {0x1E, "1"},
        {0x1F, "2"},
        {0x20, "3"},
        {0x21, "4"},
        {0x22, "5"},
        {0x23, "6"},
        {0x24, "7"},
        {0x25, "8"},
        {0x26, "9"},
        {0x27, "0"},
        {0x2A, "NUM_BACKSPACE"},
        {0x3A, "F1"},
        {0x3B, "F2"},
        {0x3C, "F3"},
        {0x3D, "F4"},
        {0x3E, "F5"},
        {0x3F, "F6"},
        {0x40, "F7"},
        {0x41, "F8"},
        {0x42, "F9"},
        {0x43, "F10"},
        {0x44, "F11"},
        {0x45, "F12"},
        {0x46, "PRINT"},
        {0x47, "SCROLL"},
        {0x48, "PUASE"},
        {0x49, "INSERT"},
        {0x4A, "HOME"},
        {0x4B, "PAGEUP"},
        {0x4C, "DELETE"},
        {0x4D, "END"},
        {0x4E, "PAGEDOWN"},
        {0x4F, "RIGHT"},
        {0x50, "LEFT"},
        {0x51, "DOWN"},
        {0x52, "UP"},
        {0x53, "NUM_LOCK"},
        {0x54, "NUM_DIV"},
        {0x55, "NUM_MUL"},
        {0x56, "NUM_MINUS"},
        {0x57, "NUM_PLUS"},
        {0x58, "ENTER"},
        {0x59, "NUM_1"},
        {0x5A, "NUM_2"},
        {0x5B, "NUM_3"},
        {0x5C, "NUM_4"},
        {0x5D, "NUM_5"},
        {0x5E, "NUM_6"},
        {0x5F, "NUM_7"},
        {0x60, "NUM_8"},
        {0x61, "NUM_9"},
        {0x62, "NUM_0"},
        {0x63, "NUM_DEL"},
        {0xF0, "LCTRL"},
        {0xF1, "LSHIFT"},
        {0xF2, "LALT"},
        {0xF3, "LGUI"},
        {0xF4, "RCTRL"},
        {0xF5, "RSHIFT"},
        {0xF6, "RALT"},
        {0xF7, "RGUI"}
};

void MacroSettings::LoadSettings(SettingsReader& reader)
{
    if(auto section = reader.OptionalSection("Macro_Config"))
    {
        utils::ini::ReadValueIfexists(section, "UsePerApplicationMacros", m_Macros.use_per_app_macro);
        utils::ini::ReadValueIfexists(section, "UseAdvancedKeyBinding", m_Macros.advanced_key_binding);
        utils::ini::ReadValueIfexists(section, "BringToForegroundKey", m_Macros.bring_to_foreground_key);
        utils::ini::ReadValueIfexists(section, "ScriptLauncherKey", m_Launcher.launcher_key);
    }

    m_Macros.ResetMacros();

    auto global = std::make_unique<MacroAppProfile>();
    auto& global_child = reader.RequiredSection("Keys_Global");
    for(auto& key : global_child)
    {
        std::string& str = key.second.data();
        reader.Track("Keys_Global", key.first, str);
        m_Macros.ParseMacroKeys(0, key.first, str, global, MacroFlags::None);
    }
    global->app_name = "Global";
    m_Macros.AddMacroProfile(std::move(global));

    /* Per-application macros live in a numbered section family. */
    for(std::size_t counter = 1; reader.CountSection("Keys_Macro" + std::to_string(counter)) == 1; ++counter)
    {
        auto profile = std::make_unique<MacroAppProfile>();
        const std::string section = "Keys_Macro" + std::to_string(counter);
        auto& child = reader.RequiredSection(section);
        for(auto& key : child)
        {
            reader.Track(section, key.first, key.second.data());
            if(key.first == "AppName")
            {
                profile->app_name = key.second.data();
                continue;
            }
            std::string& str = key.second.data();
            m_Macros.ParseMacroKeys(counter, key.first, str, profile, MacroFlags::None);
        }
        m_Macros.AddMacroProfile(std::move(profile));
    }
}

void MacroSettings::SaveMacroConfig(SettingsWriter& writer) const
{
    /* Phase 4 links this list to the kMacroKeywords table it restates by hand;
       until then it is sixteen comment lines like any other. */
    writer.Comment("Possible macro keywords: ")
        .Comment("BIND_NAME[binding name] = Set the name if macro. Should be used as first")
        .Comment("KEY_TYPE[text] = Press & release given keys in sequence to type a text")
        .Comment("KEY_SEQ[CTRL+C] = Press all given keys after each other and release it when each was pressed - ideal for key shortcats")
        .Comment("DELAY[time in ms] = Waits for given milliseconds")
        .Comment("DELAY[min ms - max ms] = Waits randomly between min ms and max ms")
        .Comment("MOUSE_MOVE[x,y] = Move mouse to given coordinates")
        .Comment("MOUSE_INTERPOLATE[x,y] = Move mouse with interpolation to given coordinates")
        .Comment("MOUSE_PRESS[key] = Press given mouse key")
        .Comment("MOUSE_RELEASE[key] = Release given mouse key")
        .Comment("MOUSE_CLICK[key] = Click (press and release) with mouse")
        .Comment("BASH[key] = Execute specified command(s) with command line and keeps terminal shown")
        .Comment("CMD[key] = Execute specified command(s) with command line without terminal")
        .Comment("CMD_XML[PageName+CommandName] = Execute predefined command from Cmds.xml")
        .Comment("CMD_FG[app_name.exe,Window title name] = Bring specified app with given title to the foreground")
        .Comment("CMD_IMG[path_to_image,offset x,offset y] = Scan for given image on screen and clicks on it if found")
        .Blank();

    writer.Section("Macro_Config")
        .Comment("Use per-application macros. AppName is searched in active window title, so window name must contain AppName")
        .Key("UsePerApplicationMacros", m_Macros.use_per_app_macro)
        .Blank()
        .Comment("If enabled, you can bind multiple key combinations with special keys like RSHIFT + 1, but can't bind SHIFT, CTRL and other special keys alone")
        .Key("UseAdvancedKeyBinding", m_Macros.advanced_key_binding)
        .Blank()
        .Comment("If set to valid key, pressing this key will bring this application to foreground or minimize it to the tray")
        .Key("BringToForegroundKey", m_Macros.bring_to_foreground_key)
        .Comment("Key to launch (.py, .js) scripts from file explorer")
        .Key("ScriptLauncherKey", m_Launcher.launcher_key)
        .Blank();
}

void MacroSettings::SaveSettings(std::ostream& out) const
{
    SettingsWriter writer(out);
    SaveMacroConfig(writer);

    /* A macro line is not a "Key = value": the value is assembled from the
       actions themselves, so these go to the stream directly. */
    int cnt = 0;
    for(auto& profile : m_Macros.GetMacros())
    {
        if(!cnt)
            writer.Section("Keys_Global");
        else
            writer.Blank().Section(std::format("Keys_Macro{}", cnt)).Key("AppName", profile->app_name);

        cnt++;
        for(auto& entry : profile->key_vec)
        {
            std::string key = std::format("{} = BIND_NAME[{}]", entry.first, profile->bind_name[entry.first]);
            for(auto& action : entry.second)
                key += action->GenerateText(TextFormat::Ini);
            writer.Out() << key << "\n";
        }
    }
    writer.Blank();
}

void MacroSettings::SaveDefaultSettings(std::ostream& out) const
{
    SettingsWriter writer(out);
    SaveMacroConfig(writer);

    writer.Section("Keys_Global");
    writer.Out() << "NUM_0 = BIND_NAME[global macro 1] KEY_SEQ[A+B+C]\n";
    writer.Out() << "NUM_1 = BIND_NAME[global macro 2] KEY_TYPE[global macro 1]\n";
    writer.Blank().Section("Keys_Macro1").Key("AppName", "Notepad");
    writer.Out() << "NUM_1 = BIND_NAME[close notepad++] KEY_TYPE[test string from WindowsHelper.exe] DELAY[100] KEY_TYPE[Closing window...] DELAY[100-3000] KEY_SEQ[LALT+F4] DELAY[100] KEY_SEQ[RIGHT] KEY_SEQ[ENTER]\n";
    writer.Blank();
}
