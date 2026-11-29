#include "SettingsIniDocument.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <limits>
#include <thread>

#ifdef _WIN32
/* MoveFileExW: std::filesystem::rename maps to it, but without
   MOVEFILE_WRITE_THROUGH, which is the half that makes the replace durable.
   NOMINMAX because this target does not define it globally and this file
   uses std::numeric_limits<...>::max(). */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <unistd.h>
#endif

namespace
{
std::string_view Trim(std::string_view value)
{
    while(!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
        value.remove_prefix(1);
    while(!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
        value.remove_suffix(1);
    return value;
}

std::string Normalize(std::string_view value)
{
    std::string normalized;
    normalized.reserve(value.size());
    for(const unsigned char character : value)
    {
        if(character == '_' || character == '-' || std::isspace(character))
            continue;
        normalized.push_back(static_cast<char>(std::tolower(character)));
    }
    return normalized;
}

std::size_t FindInlineComment(std::string_view line, std::size_t begin)
{
    for(std::size_t index = begin; index < line.size(); ++index)
    {
        if((line[index] == '#' || line[index] == ';') &&
            (index == begin || std::isspace(static_cast<unsigned char>(line[index - 1]))))
        {
            return index;
        }
    }
    return std::string_view::npos;
}
}

bool SettingsIniDocument::IsEditableSection(std::string_view section)
{
    const std::string normalized = Normalize(section);
    if(normalized == "macroconfig" || normalized == "keysglobal" || normalized.starts_with("keysmacro"))
        return false;
    if(normalized == "backupsettings" || normalized.starts_with("backup"))
        return false;
    if(normalized == "cmdexecutor" || normalized == "commandexecutor")
        return false;
    return !normalized.empty();
}

bool SettingsIniDocument::Parse(std::string content, std::string& error)
{
    m_lines.clear();
    m_entries.clear();
    error.clear();

    std::size_t offset = 0;
    while(offset < content.size())
    {
        const std::size_t line_end = content.find_first_of("\r\n", offset);
        Line line;
        if(line_end == std::string::npos)
        {
            line.content = content.substr(offset);
            offset = content.size();
        }
        else
        {
            line.content = content.substr(offset, line_end - offset);
            if(content[line_end] == '\r' && line_end + 1 < content.size() && content[line_end + 1] == '\n')
            {
                line.ending = "\r\n";
                offset = line_end + 2;
            }
            else
            {
                line.ending.assign(1, content[line_end]);
                offset = line_end + 1;
            }
        }
        m_lines.push_back(std::move(line));
    }

    if(content.empty())
    {
        error = "settings.ini is empty";
        return false;
    }

    std::string current_section;
    for(std::size_t line_index = 0; line_index < m_lines.size(); ++line_index)
    {
        const std::string_view line = m_lines[line_index].content;
        const std::string_view trimmed = Trim(line);
        if(trimmed.empty() || trimmed.front() == '#' || trimmed.front() == ';')
            continue;

        if(trimmed.front() == '[')
        {
            const std::size_t closing = trimmed.find(']');
            if(closing == std::string_view::npos)
            {
                error = "Malformed section header at line " + std::to_string(line_index + 1);
                return false;
            }
            current_section = std::string(Trim(trimmed.substr(1, closing - 1)));
            continue;
        }

        if(current_section.empty() || !IsEditableSection(current_section))
            continue;

        const std::size_t equals = line.find('=');
        if(equals == std::string_view::npos)
            continue;

        const std::string_view key = Trim(line.substr(0, equals));
        if(key.empty())
            continue;

        std::size_t value_begin = equals + 1;
        while(value_begin < line.size() && std::isspace(static_cast<unsigned char>(line[value_begin])))
            ++value_begin;

        const std::size_t comment_begin = FindInlineComment(line, value_begin);
        std::size_t value_end = comment_begin == std::string_view::npos ? line.size() : comment_begin;
        while(value_end > value_begin && std::isspace(static_cast<unsigned char>(line[value_end - 1])))
            --value_end;

        Entry entry;
        entry.section = current_section;
        entry.key = std::string(key);
        entry.value = std::string(line.substr(value_begin, value_end - value_begin));
        if(comment_begin != std::string_view::npos)
            entry.comment = std::string(Trim(line.substr(comment_begin + 1)));
        entry.line_index = line_index;
        entry.value_begin = value_begin;
        entry.value_end = value_end;

        m_lines[line_index].entry_index = m_entries.size();
        m_entries.push_back(std::move(entry));
    }

    if(m_entries.empty())
    {
        error = "settings.ini does not contain editable settings";
        return false;
    }
    return true;
}

std::string SettingsIniDocument::Render() const
{
    std::string rendered;
    for(const Line& line : m_lines)
    {
        if(line.entry_index == std::numeric_limits<std::size_t>::max())
        {
            rendered += line.content;
        }
        else
        {
            const Entry& entry = m_entries[line.entry_index];
            rendered.append(line.content, 0, entry.value_begin);
            rendered += entry.value;
            rendered.append(line.content, entry.value_end, std::string::npos);
        }
        rendered += line.ending;
    }
    return rendered;
}

bool SettingsIniDocument::SetMacroBinding(std::string_view section, std::string_view key,
    std::optional<std::string_view> value, std::string& error, std::optional<std::string_view> expectedApp)
{
    if(m_lines.empty() || (section != "Keys_Global" && !section.starts_with("Keys_Macro")))
    {
        error = "A loaded macro profile is required.";
        return false;
    }
    constexpr auto missing = std::string_view::npos;
    std::size_t first = missing, last = m_lines.size(), binding = missing;
    std::string_view application;
    for(std::size_t i = 0; i < m_lines.size(); ++i)
    {
        const auto line = Trim(m_lines[i].content);
        if(line.starts_with('['))
        {
            if(first != missing)
            {
                last = i;
                break;
            }
            if(Trim(line.substr(1, line.find(']') - 1)) == section)
                first = i + 1;
        }
        else if(first != missing && !line.empty() && line.front() != '#' && line.front() != ';')
        {
            const auto equals = line.find('=');
            if(equals != std::string_view::npos)
            {
                const auto name = Trim(line.substr(0, equals));
                if(name == key)
                    binding = i;
                if(name == "AppName")
                    application = Trim(line.substr(equals + 1));
            }
        }
    }

    if(expectedApp && (first == missing || application != *expectedApp))
    {
        error = "The application profile changed on disk. Reload settings before editing it.";
        return false;
    }

    if(binding != missing)
    {
        const auto index = static_cast<std::ptrdiff_t>(binding);
        if(value)
        {
            auto& line = m_lines[binding].content;
            const auto equals = line.find('=');
            const auto begin = line.find_first_not_of(" \t", equals + 1);
            line.replace(begin == std::string::npos ? line.size() : begin, std::string::npos, *value);
        }
        else
            m_lines.erase(m_lines.begin() + index);
    }
    else if(value)
    {
        const auto ending = m_lines.front().ending == "\r\n" ? "\r\n" : "\n";
        if(first == missing)
        {
            if(section != "Keys_Global")
            {
                error = "The selected application profile is missing from settings.ini.";
                return false;
            }
            if(m_lines.back().ending.empty())
                m_lines.back().ending = ending;
            m_lines.push_back({ "[" + std::string(section) + "]", ending });
            first = last = m_lines.size();
        }
        while(last > first && Trim(m_lines[last - 1].content).empty())
            --last;
        if(last > 0 && m_lines[last - 1].ending.empty())
            m_lines[last - 1].ending = ending;
        m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(last),
            Line{ std::string(key) + " = " + std::string(*value), ending });
    }
    return Parse(Render(), error);
}

bool SettingsIniDocument::LoadFromFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream input(path, std::ios::binary);
    if(!input.is_open())
    {
        error = "Unable to open " + path.generic_string();
        return false;
    }
    std::string content{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return Parse(std::move(content), error);
}

bool SettingsIniDocument::SaveToFileAtomically(const std::filesystem::path& path, std::string& error) const
{
    return settings_ini::WriteAtomically(path, Render(), error);
}

bool settings_ini::WriteAtomically(const std::filesystem::path& path, std::string_view contents,
    std::string& error)
{
    error.clear();
    std::error_code path_error;
    const auto settings_path = std::filesystem::absolute(path, path_error).lexically_normal();
    if(path_error)
    {
        error = "Unable to resolve the settings path: " + path_error.message();
        return false;
    }

#ifdef _WIN32
    const auto process_id = GetCurrentProcessId();
#else
    const auto process_id = getpid();
#endif
    static std::atomic<std::uint64_t> next_temp_id{ 0 };
    std::filesystem::path temporary_path;
    std::FILE* output = nullptr;
    for(unsigned attempt = 0; attempt != 32; ++attempt)
    {
        temporary_path = settings_path;
        temporary_path += "." + std::to_string(process_id) + "." +
            std::to_string(next_temp_id.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
#ifdef _WIN32
        const int open_result = _wfopen_s(&output, temporary_path.c_str(), L"wbx");
#else
        output = std::fopen(temporary_path.c_str(), "wbx");
        const int open_result = output ? 0 : errno;
#endif
        if(output)
            break;
        if(open_result != EEXIST)
        {
            error = "Unable to create a temporary settings file: " +
                std::error_code(open_result, std::generic_category()).message();
            return false;
        }
    }
    if(!output)
    {
        error = "Unable to find an unused temporary settings filename";
        return false;
    }

    const bool written = contents.empty() || std::fwrite(contents.data(), 1, contents.size(), output) == contents.size();
    const bool closed = std::fclose(output) == 0;
    if(!written || !closed)
    {
        std::error_code remove_error;
        std::filesystem::remove(temporary_path, remove_error);
        error = "Failed while writing or closing the temporary settings file";
        return false;
    }

#ifdef _WIN32
    DWORD replace_error = ERROR_SUCCESS;
    for(unsigned attempt = 0; attempt != 6; ++attempt)
    {
        if(MoveFileExW(temporary_path.c_str(), settings_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        replace_error = GetLastError();
        // A simultaneous replacement can temporarily hold the destination open.
        if(replace_error != ERROR_SHARING_VIOLATION && replace_error != ERROR_LOCK_VIOLATION &&
            replace_error != ERROR_ACCESS_DENIED && replace_error != ERROR_ALREADY_EXISTS &&
            replace_error != ERROR_FILE_EXISTS)
            break;
        if(attempt != 5)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::error_code remove_error;
    std::filesystem::remove(temporary_path, remove_error);
    error = "Unable to replace " + settings_path.filename().generic_string()
        + " (Windows error " + std::to_string(replace_error) + ")";
    return false;
#else
    std::error_code rename_error;
    std::filesystem::rename(temporary_path, settings_path, rename_error);
    if(rename_error)
    {
        error = "Unable to replace " + settings_path.filename().generic_string()
            + ": " + rename_error.message();
        std::error_code remove_error;
        std::filesystem::remove(temporary_path, remove_error);
        return false;
    }
    return true;
#endif
}
