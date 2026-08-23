#pragma once

#include "utils/CSingleton.hpp"

#include <stdarg.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <ctime>
#include <deque>
#include <format>
#include <fstream>
#include <filesystem>
#include <mutex>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "interface/ILogHelper.hpp"

#ifndef _WIN32
#include <fmt/format.h>
#include <fmt/chrono.h>
#endif

template<class> inline constexpr bool always_false_v = false;

// !\brief Narrow a log line for the byte-oriented sinks (log file, log panel).
// Log text is ASCII in practice; this makes the conversion explicit rather than
// relying on an implicit wchar_t -> char truncation.
template<class StringT>
[[nodiscard]] inline std::string NarrowLogText(const StringT& in)
{
    if constexpr(std::is_same_v<StringT, std::string>)
        return in;
    else
    {
        std::string out;
        out.reserve(in.size());
        for(const auto ch : in)
            out.push_back(static_cast<char>(ch));
        return out;
    }
}

#ifdef _WIN32
#define DBG(str, ...) \
    {\
        char __debug_format_str[64]; \
        snprintf(__debug_format_str, sizeof(__debug_format_str), str, __VA_ARGS__); \
        OutputDebugStringA(__debug_format_str); \
    }

#define DBGW(str, ...) \
    {\
        wchar_t __debug_format_str[128]; \
        wsprintfW(__debug_format_str, str, __VA_ARGS__); \
        OutputDebugStringW(__debug_format_str); \
    }
#else
#define DBG(str, ...) \
    { \
        fprintf(stderr, str, ##__VA_ARGS__); \
    }

#define DBGW(str, ...) \
    { \
        fwprintf(stderr, str, ##__VA_ARGS__); \
    }
#endif

enum LogLevel
{
    Debug,
    Verbose,
    Normal,
    Notification,
    Warning,
    Error,
    Critical
};

#define WIDEN(quote) WIDEN2(quote)
#define WIDEN2(quote) L##quote

class LogEntry
{
public:
    LogEntry(std::string file_, std::string message_) :
        file(std::move(file_)), message(std::move(message_))
    {

    }

    std::string file;
    std::string message;
};

#define LOG_GUI_FORMAT "{:%Y.%m.%d %H:%M:%S} [{}] {}"
#define LOG_FILE_FORMAT "{:%Y.%m.%d %H:%M:%S} [{}] [{}:{} - {}] {}\n"

// Explicit specializations of member templates must live at namespace scope
// (MSVC accepts class-scope specializations as an extension; GCC/Clang do not).
template <class T>
struct HelperTraits
{
    static_assert(always_false_v<T>, "Invalid type. Only std::string and std::wstring are accepted!");
};

template <>
struct HelperTraits<std::string>
{
    static constexpr std::string_view serverities[] = { "Debug", "Verbose", "Normal", "Notification", "Warning", "Error", "Critical" };
    static constexpr char slash = '/';
    static constexpr char backslash = '\\';
    static constexpr std::string_view gui_str = LOG_GUI_FORMAT;
    static constexpr std::string_view log_str = LOG_FILE_FORMAT;
};

template <>
struct HelperTraits<std::wstring>
{
    static constexpr std::wstring_view serverities[] = { L"Debug", L"Verbose", L"Normal", L"Notification", L"Warning", L"Error", L"Critical"};
    static constexpr wchar_t slash = L'/';
    static constexpr wchar_t backslash = L'\\';
    static constexpr std::wstring_view gui_str = WIDEN(LOG_GUI_FORMAT);
    static constexpr std::wstring_view log_str = WIDEN(LOG_FILE_FORMAT);
};

template <typename T> struct get_fmt_mkarg_type;
template <> struct get_fmt_mkarg_type<const wchar_t*> { using type = std::wformat_context; };
template <> struct get_fmt_mkarg_type<const wchar_t> { using type = std::wformat_context; };
template <> struct get_fmt_mkarg_type<wchar_t> { using type = std::wformat_context; };
template <> struct get_fmt_mkarg_type<const char*> { using type = std::format_context; };
template <> struct get_fmt_mkarg_type<const char> { using type = std::format_context; };
template <> struct get_fmt_mkarg_type<char> { using type = std::format_context; };

template <typename T> struct get_fmt_ret_string_type;
template <> struct get_fmt_ret_string_type<const wchar_t*> { using type = std::wstring; };
template <> struct get_fmt_ret_string_type<const wchar_t> { using type = std::wstring; };
template <> struct get_fmt_ret_string_type<wchar_t> { using type = std::wstring; };
template <> struct get_fmt_ret_string_type<const char*> { using type = std::string; };
template <> struct get_fmt_ret_string_type<const char> { using type = std::string; };
template <> struct get_fmt_ret_string_type<char> { using type = std::string; };

class SettingsReader;
class SettingsWriter;

class Logger : public CSingleton < Logger >
{
    friend class CSingleton < Logger >;
public:
    Logger();
    ~Logger() = default;

    void SetLogHelper(ILogHelper* helper);

    // !\brief Set default log level
    // !\param level [in] Log level
    void SetDefaultLogLevel(LogLevel level);

    // !\brief Get default log level
    // !\return Log level
    LogLevel GetDefaultLogLevel() const;

    // !\brief Set default log level as string
    // !\param level [in] Set log level as string
    // !\return Log level
    void SetLogLevelAsString(const std::string& level);

    // !\brief Get default log level as string
    const std::string GetLogLevelAsString() const;

    // !\brief Set log filters as string separated by | character
    // !\brief Read and write the two keys this logger owns.
    //
    // They live in the [App] block, where every settings.ini has them, so
    // Settings' binding calls these rather than spelling the logger's field
    // names itself - which was the other half of the Settings <-> Logger pair.
    void LoadSettingsFrom(SettingsReader& reader, std::string_view section);
    void WriteSettingsTo(SettingsWriter& writer) const;

    void SetLogFilters(const std::string& filter_list);

    // !\brief Get log filters as string separated by | character
    std::string GetLogFilters() const;

    // !\brief Execute search for a specific string in the log file
    // !\brief log_level Log level name in string format
    bool SearchInLogFile(std::string_view filter, std::string_view log_level);

    template<typename T>
    size_t strlen_helper(T input)
    {
        using X = std::decay_t<decltype(input)>;
        if constexpr(std::is_same_v<X, const char*>)
        {
            return strlen(input);
        }
        else if constexpr(std::is_same_v<X, const wchar_t*>)
        {
            return std::wstring(input).length();
        }
        else
        {
            static_assert(always_false_v<X>, "Invalid type. Only const char* and const wchar_t* are accepted!");
        }
    }

    template<class T, typename... Args>
    void LogInternal(LogLevel lvl, const std::source_location& location, std::basic_string_view<T> msg, Args &&...args)
    {
        using string_type = get_fmt_ret_string_type<T>::type;

        /* Both rejection tests read only the caller's arguments, so they run
           before any formatting: a suppressed line must not pay for vformat
           twice plus a time-zone lookup. */
        if(lvl < m_DefaultLogLevel)
            return;

        for(auto& i : m_LogFilters)
        {
            if(i.empty()) continue;
            if(std::search(msg.begin(), msg.end(), i.begin(), i.end()) != msg.end())
            {
                return;
            }
        }

        typename get_fmt_ret_string_type<T>::type formatted_msg = (sizeof...(args) != 0) ? std::vformat(msg, std::make_format_args<typename get_fmt_mkarg_type<T>::type>(args...)) : msg.data();
        const auto now = std::chrono::current_zone()->to_local(std::chrono::system_clock::now());
        const auto now_truncated_to_ms = std::chrono::floor<std::chrono::milliseconds>(now);
        typename get_fmt_ret_string_type<T>::type str = std::vformat(HelperTraits<string_type>::gui_str, std::make_format_args<typename get_fmt_mkarg_type<T>::type>(now_truncated_to_ms, HelperTraits<string_type>::serverities[lvl], formatted_msg));

        std::unique_lock lock(m_mutex);

        const char* file_name_only = nullptr;
        const char* filename = location.file_name();  /* get filename from file path - __FILE__ macro gives abosulte path for filename */
        /* source_location::file_name() is always narrow, so the separators are
           compared as char whatever character type the message uses. The scan
           starts at the last character, not at the terminating NUL. */
        for(std::size_t i = strlen_helper(location.file_name()); i > 0; i--)
        {
            const char c = filename[i - 1];
            if(c == '/' || c == '\\')
            {
                file_name_only = &filename[i];
                break;
            }
        }

        if(lvl >= LogLevel::Verbose && lvl <= LogLevel::Critical)
        {
            /* if we're using wide strings */
            if constexpr(std::is_same_v<string_type, std::wstring>)
            {
                std::string str_filename = std::string(file_name_only);
                std::string str_function = std::string(location.function_name());

                std::wstring wfilename_only = std::wstring(str_filename.begin(), str_filename.end());
                std::wstring wfunction_name = std::wstring(str_function.begin(), str_function.end());
                std::wstring out_log = std::format(HelperTraits<string_type>::log_str, now_truncated_to_ms, HelperTraits<string_type>::serverities[lvl], wfilename_only, location.line(), wfunction_name, formatted_msg);
                fLog << NarrowLogText(out_log);
            }
            else
            {
                fLog << std::format(HelperTraits<string_type>::log_str, now_truncated_to_ms, HelperTraits<string_type>::serverities[lvl], file_name_only, location.line(), location.function_name(), formatted_msg);
            }

            fLog.flush();  /* File operation is handled directly here (at least for now - no time for fully async logger), it's not an expensive operation on modern SSDs */
        }

        /* The whole path is the fallback: the search above finds no separator for
           a bare file name, and it leaves file_name_only null. */
        const char* short_name = file_name_only ? file_name_only : filename;

        /* Drained by AppendPreinitedEntries once a log view registers itself. A
           run without one - tests, CI, any headless service - never drains, so
           the queue keeps the most recent entries and drops the oldest instead
           of growing for the lifetime of the process. */
        if(preinit_entries.size() >= kMaxPendingEntries)
            preinit_entries.pop_front();
        preinit_entries.push_back({ std::string(short_name), NarrowLogText(str) });
    }

    template<typename... Args>
    void LogM(LogLevel lvl, const std::source_location& location, std::string_view msg, Args &&...args)
    {
        LogInternal(lvl, location, msg, std::forward<Args>(args)...);
    }

    template<typename... Args>
    void LogW(LogLevel lvl, const std::source_location& location, std::wstring_view msg, Args &&...args)
    {
        LogInternal(lvl, location, msg, std::forward<Args>(args)...);
    }

    // !\brief Write given log message to logfile.txt & LogPanel
    // !\param lvl [in] Serverity level
    // !\param file [in] Filename where the call comes from
    // !\param line [in] Line in source file where the call comes from
    // !\param function [in] Function name in source file where the call comes from
    // !\param msg [in] Message to log
    // !\param args [in] va_args arguments for std::format
    template<typename F = const char*, typename G = const char*, class T, typename... Args>
    void Log(LogLevel lvl, const std::source_location& location, T msg, Args &&...args)
    {
        using X = std::decay_t<decltype(msg)>;
        if constexpr(std::is_same_v<X, const char*>)
        {
            LogM(lvl, location, msg, std::forward<Args>(args)...);
        }
        else if constexpr(std::is_same_v<X, const wchar_t*>)
        {
            LogW(lvl, location, msg, std::forward<Args>(args)...);
        }
        else
        {
            static_assert(always_false_v<X>, "Invalid type. Only const char* and const wchar_t* are accepted!");
        }
    }
    // !\brief Append log messages to log panel which were logged before log panel was constructor
    void AppendPreinitedEntries();

    // !\brief Tick funciton
    void Tick();

private:
    LogLevel StringToLogLevel(const std::string& level);

    std::string LogLevelToString(LogLevel level) const;

    // !\brief Default log level
    LogLevel m_DefaultLogLevel = LogLevel::Verbose;

    // !\brief File handle for log 
    std::ofstream fLog;

    // !\brief Upper bound on undrained entries, see LogInternal.
    static constexpr std::size_t kMaxPendingEntries = 1000;

    // !\brief Log messages waiting to be published to the log view
    std::deque<LogEntry> preinit_entries;

    // !\brief Pointer to LogPanel
    ILogHelper* m_helper = nullptr;
    std::mutex m_helperMutex;

    // !\brief Log filters
    std::vector<std::string> m_LogFilters;

    // !\brief Logger's mutex
    std::mutex m_mutex;
};

/* Global LOG function */
template <typename... Ts>
struct LOG
{
    LOG(LogLevel lvl, Ts&&... ts, const std::source_location& loc = std::source_location::current())
    {
        Logger::Get()->Log(lvl, loc, std::forward<Ts>(ts)...);
    }
    ~LOG() = default;
};

template <typename... Ts>
LOG(LogLevel lvl, Ts&&...) -> LOG<Ts...>;
