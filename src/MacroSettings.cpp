#include "pch_core.hpp"
#include "CustomMacro.hpp"
#include "SettingsReader.hpp"
#include "SettingsIniDocument.hpp"
#include "SettingsWriter.hpp"
#include "ScriptLauncher.hpp"
#include "utils/XmlDocument.hpp"
#include "Logger.hpp"
#include "Utils.hpp"

#include <ostream>
#include <sstream>

/* Reading and writing the macro section of the ini file. */

void MacroSettings::LoadSettings(SettingsReader& reader)
{
    if(auto section = reader.OptionalSection("Macro_Config"))
    {
        const std::lock_guard lock(m_Macros.m_macroMutex);
        bool advanced = m_Macros.advanced_key_binding;
        utils::ini::ReadValueIfexists(section, "UsePerApplicationMacros", m_Macros.use_per_app_macro);
        utils::ini::ReadValueIfexists(section, "UseAdvancedKeyBinding", advanced);
        m_Macros.advanced_key_binding = advanced;
        utils::ini::ReadValueIfexists(section, "BringToForegroundKey", m_Macros.bring_to_foreground_key);
        utils::ini::ReadValueIfexists(section, "ScriptLauncherKey", m_Launcher.launcher_key);
    }

    std::vector<std::unique_ptr<MacroAppProfile>> profiles;
    auto global = std::make_unique<MacroAppProfile>();
    if(const auto global_child = reader.OptionalSection("Keys_Global"))
    {
        for(const auto& key : *global_child)
        {
            reader.Track("Keys_Global", key.first, key.second.data());
            m_Macros.ParseMacroKeys(key.first, key.second.data(), *global, MacroFlags::None);
        }
    }
    global->app_name = "Global";
    profiles.push_back(std::move(global));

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
            m_Macros.ParseMacroKeys(key.first, key.second.data(), *profile, MacroFlags::None);
        }
        profiles.push_back(std::move(profile));
    }
    const std::lock_guard lock(m_Macros.m_macroMutex);
    m_Macros.macros = std::move(profiles);
}

void MacroSettings::SaveMacroConfig(SettingsWriter& writer) const
{
    /* Written from the same table the parser reads, so a new keyword is one
       row rather than a row here and a comment line there. The order follows
       the table, which is ordered to match what settings.example.ini
       already ships. */
    writer.Comment("Possible macro keywords: ");
    for(const macro_keywords::Keyword& keyword : macro_keywords::kAll)
    {
        writer.Comment(std::string(keyword.help));
        if(!keyword.help_alternate.empty())
            writer.Comment(std::string(keyword.help_alternate));
    }
    writer.Blank();

    writer.Section("Macro_Config")
        .Comment("Use per-application macros. AppName is searched in active window title, so window name must contain AppName")
        .Key("UsePerApplicationMacros", m_Macros.use_per_app_macro)
        .Blank()
        .Comment("If enabled, you can bind multiple key combinations with special keys like RSHIFT + 1, but can't bind SHIFT, CTRL and other special keys alone")
        .Key("UseAdvancedKeyBinding", m_Macros.advanced_key_binding.load())
        .Blank()
        .Comment("If set to valid key, pressing this key will bring this application to foreground or minimize it to the tray")
        .Key("BringToForegroundKey", m_Macros.bring_to_foreground_key)
        .Comment("Key to launch (.py, .js) scripts from file explorer")
        .Key("ScriptLauncherKey", m_Launcher.launcher_key)
        .Blank();
}

void MacroSettings::SaveSettings(std::ostream& out) const
{
    const std::lock_guard lock(m_Macros.m_macroMutex);
    SettingsWriter writer(out);
    SaveMacroConfig(writer);

    /* A macro line is not a "Key = value": the value is assembled from the
       actions themselves, so these go to the stream directly. */
    int cnt = 0;
    for(const auto& profile : m_Macros.macros)
    {
        if(!cnt)
            writer.Section("Keys_Global");
        else
            writer.Blank().Section(std::format("Keys_Macro{}", cnt)).Key("AppName", profile->app_name);

        cnt++;
        for(const auto& entry : profile->key_vec)
        {
            const auto name = profile->bind_name.find(entry.first);
            std::string key = std::format("{} = BIND_NAME[{}]", entry.first,
                name != profile->bind_name.end() ? name->second : "Unknown macro");
            for(const auto& action : entry.second)
                key += action->GenerateText(TextFormat::Ini);
            writer.Out() << key << "\n";
        }
    }
    writer.Blank();
}

std::vector<std::string> MacroSettings::ProfileNames() const
{
    const std::lock_guard lock(m_Macros.m_macroMutex);
    std::vector<std::string> names;
    for(const auto& profile : m_Macros.macros)
        names.push_back(profile->app_name);
    return names;
}

MacroBindingEdit MacroSettings::Binding(std::size_t profile, const std::string& key) const
{
    const std::lock_guard lock(m_Macros.m_macroMutex);
    MacroBindingEdit edit;
    if(profile >= m_Macros.macros.size())
        return edit;
    const auto& source = *m_Macros.macros[profile];
    const auto entry = source.key_vec.find(key);
    if(entry == source.key_vec.end())
        return edit;
    if(const auto name = source.bind_name.find(key); name != source.bind_name.end())
        edit.name = name->second;
    const auto flag = source.flags.find(key);
    edit.alarm = flag != source.flags.end() && flag->second == MacroFlags::Alarm;
    for(const auto& action : entry->second)
    {
        const auto text = action->GenerateText(TextFormat::Ini);
        const std::string_view token(text.data(), text.find('[') + 1);
        const auto keyword = std::ranges::find_if(macro_keywords::kAll,
            [token](const auto& spec) { return token.starts_with(' ') && token.substr(1) == spec.token; });
        if(keyword != macro_keywords::kAll.end())
            edit.actions.push_back({ static_cast<std::size_t>(keyword - macro_keywords::kAll.begin()),
                action->GenerateText(TextFormat::Plain) });
    }
    return edit;
}

namespace
{
bool FitsIni(std::string_view text)
{
    return text.find_first_of(std::string_view("]\r\n\0", 4)) == std::string_view::npos;
}

bool ValidEditorArgument(std::string_view token, std::string argument)
{
    if(token == "KEY_TYPE[")
        return !argument.empty();
    if(argument.find_first_not_of(" \t") == std::string::npos)
        return false;
    if(token == "KEY_SEQ[" || token == "DELAY[" || token == "MOUSE_MOVE[" || token == "MOUSE_INTERPOLATE[")
        boost::erase_all(argument, " ");
    const auto split = [&](char separator)
    {
        std::vector<std::string> parts;
        boost::split(parts, argument, boost::is_any_of(std::string(1, separator)));
        return parts;
    };
    if(token == "KEY_SEQ[")
        return std::ranges::all_of(split('+'), [](const auto& key) { return CustomMacro::GetKeyScanCode(key) != 0xffff; });
    if(token == "DELAY[")
    {
        const auto parts = split('-');
        const auto first = utils::TryParse<int>(parts.front());
        const auto last = utils::TryParse<int>(parts.back());
        return parts.size() <= 2 && first && last && *first >= 0 && *last >= *first;
    }
    if(token == "MOUSE_MOVE[" || token == "MOUSE_INTERPOLATE[")
    {
        const auto parts = split(',');
        return parts.size() == 2 && utils::TryParse<int>(parts[0]) && utils::TryParse<int>(parts[1]);
    }
    if(token == "CMD_XML[" || token == "CMD_FG[")
    {
        const auto parts = split(token == "CMD_XML[" ? '+' : ',');
        return parts.size() == 2 && !parts[0].empty() && (token == "CMD_FG[" || !parts[1].empty());
    }
    if(token == "CMD_IMG[")
    {
        const auto parts = split(',');
        return parts.size() == 3 && !parts[0].empty() && utils::TryParse<int>(parts[1]) && utils::TryParse<int>(parts[2]);
    }
    return true;
}
}

bool MacroSettings::SaveBinding(std::size_t profile, const std::string& key, const MacroBindingEdit& edit,
    std::string& error, const std::filesystem::path& path)
{
    if(!FitsIni(edit.name))
    {
        error = "The macro name cannot contain a closing bracket or a line break.";
        return false;
    }
    const auto name = edit.name.empty() ? key : edit.name;
    std::string script = "BIND_NAME[" + name + "]";
    std::vector<std::shared_ptr<IKey>> actions;
    for(std::size_t i = 0; i < edit.actions.size(); ++i)
    {
        const auto& entry = edit.actions[i];
        if(entry.keyword == 0 || entry.keyword >= macro_keywords::kAll.size())
        {
            error = "Choose an action type.";
            return false;
        }
        const auto& spec = macro_keywords::kAll[entry.keyword];
        if(!FitsIni(entry.argument) || !ValidEditorArgument(spec.token, entry.argument))
        {
            error = std::format("Check action {}. {}. Values cannot contain a closing bracket or a line break.",
                i + 1, spec.help);
            return false;
        }
        try
        {
            actions.push_back(spec.create(std::string(entry.argument)));
        }
        catch(const std::exception& e)
        {
            error = std::format("Action {} has an invalid value. {}", i + 1, e.what());
            return false;
        }
        script += ' ';
        script += spec.token;
        script += entry.argument;
        script += ']';
    }

    const std::lock_guard lock(m_Macros.m_macroMutex);
    if(profile >= m_Macros.macros.size())
    {
        error = "The selected macro profile is no longer available.";
        return false;
    }
    auto& target = *m_Macros.macros[profile];
    const auto flag = target.flags.find(key);
    if(flag != target.flags.end() && flag->second == MacroFlags::Alarm)
    {
        error = "This key triggers an alarm. Edit that binding in the alarm settings.";
        return false;
    }
    if(const auto owner = m_Macros.ReservedKeyOwner(key); !owner.empty())
    {
        error = "This key is assigned to " + owner + ".";
        return false;
    }

    const auto section = profile == 0 ? "Keys_Global" : "Keys_Macro" + std::to_string(profile);
    const auto appName = profile == 0 ? std::nullopt : std::optional<std::string_view>(target.app_name);
    SettingsIniDocument document;
    const auto value = actions.empty() ? std::nullopt : std::optional<std::string_view>(script);
    if(!document.LoadFromFile(path, error) || !document.SetMacroBinding(section, key, value, error, appName) ||
        !document.SaveToFileAtomically(path, error))
        return false;

    if(actions.empty())
    {
        target.key_vec.erase(key);
        target.bind_name.erase(key);
        target.flags.erase(key);
    }
    else
    {
        target.key_vec.insert_or_assign(key, std::move(actions));
        target.bind_name.insert_or_assign(key, name);
        target.flags.insert_or_assign(key, MacroFlags::None);
    }
    return true;
}

void MacroSettings::SaveDefaultSettings(std::ostream& out) const
{
    SettingsWriter writer(out);
    SaveMacroConfig(writer);

    writer.Section("Keys_Global")
        .Key("G1", "BIND_NAME[uint8_t] KEY_TYPE[uint8_t]")
        .Key("G4", "BIND_NAME[uint16_t] KEY_TYPE[uint16_t]")
        .Key("G7", "BIND_NAME[uint32_t] KEY_TYPE[uint32_t]")
        .Key("G10", "BIND_NAME[uint64_t] KEY_TYPE[uint64_t]")
        .Key("G13", "BIND_NAME[CE_email] KEY_TYPE[a.kiss@compactelectric.at]");
    writer.Blank().Section("Keys_Macro1").Key("AppName", "Notepad");
    writer.Out() << "NUM_1 = BIND_NAME[close notepad++] KEY_TYPE[test string from WindowsHelper.exe] DELAY[100] KEY_TYPE[Closing window...] DELAY[100-3000] KEY_SEQ[LALT+F4] DELAY[100] KEY_SEQ[RIGHT] KEY_SEQ[ENTER]\n";
    writer.Blank();
}
