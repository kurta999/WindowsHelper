// A headless replacement for src/Logger.cpp, shared by both application test
// targets.
//
// Logger's formatting and file output live entirely in Logger.hpp, so the end
// to end tests get the real logging behaviour by linking this translation unit
// instead. The only thing left out is Logger::AppendPreinitedEntries, whose
// production body reaches into the wxWidgets main frame; without it the tests
// need no wxApp instance and no GUI event loop.

#include "pch.hpp"

namespace
{
constexpr const char* E2E_LOG_FILENAME = "./headless-tests.log";
}

Logger::Logger()
{
    fLog.open(E2E_LOG_FILENAME, std::ofstream::binary);
}

void Logger::SetLogHelper(ILogHelper* helper)
{
    std::scoped_lock lock(m_helperMutex);
    m_helper = helper;
}

void Logger::SetDefaultLogLevel(LogLevel level)
{
    m_DefaultLogLevel = level;
}

LogLevel Logger::GetDefaultLogLevel() const
{
    return m_DefaultLogLevel;
}

/* The real logger reads and writes its two [App] keys itself; the headless
   build has no settings file, so these are inert. */
void Logger::LoadSettingsFrom(SettingsReader&, std::string_view)
{
}

void Logger::WriteSettingsTo(SettingsWriter&) const
{
}

void Logger::SetLogLevelAsString(const std::string& level)
{
    m_DefaultLogLevel = StringToLogLevel(level);
}

const std::string Logger::GetLogLevelAsString() const
{
    return LogLevelToString(m_DefaultLogLevel);
}

void Logger::SetLogFilters(const std::string& filter_list)
{
    m_LogFilters.clear();
    std::vector<std::string> filters;
    boost::split(filters, filter_list, [](char input) { return input == '|'; }, boost::algorithm::token_compress_on);
    for(const auto& filter : filters)
    {
        if(filter.empty()) continue;
        m_LogFilters.push_back(filter);
    }
}

std::string Logger::GetLogFilters() const
{
    std::string ret;
    for(const auto& filter : m_LogFilters)
        ret += filter + "|";
    return ret;
}

bool Logger::SearchInLogFile(std::string_view, std::string_view)
{
    return false;
}

void Logger::AppendPreinitedEntries()
{
    std::unique_lock lock(m_mutex);
    preinit_entries.clear();
}

void Logger::Tick()
{
    AppendPreinitedEntries();
}

LogLevel Logger::StringToLogLevel(const std::string& level)
{
    if(boost::algorithm::icontains(level, "Debug"))        return LogLevel::Debug;
    if(boost::algorithm::icontains(level, "Verbose"))      return LogLevel::Verbose;
    if(boost::algorithm::icontains(level, "Normal"))       return LogLevel::Normal;
    if(boost::algorithm::icontains(level, "Notification")) return LogLevel::Notification;
    if(boost::algorithm::icontains(level, "Warning"))      return LogLevel::Warning;
    if(boost::algorithm::icontains(level, "Error"))        return LogLevel::Error;
    if(boost::algorithm::icontains(level, "Critical"))     return LogLevel::Critical;
    return LogLevel::Verbose;
}

std::string Logger::LogLevelToString(LogLevel level) const
{
    switch(level)
    {
        case LogLevel::Debug:        return "Debug";
        case LogLevel::Verbose:      return "Verbose";
        case LogLevel::Normal:       return "Normal";
        case LogLevel::Notification: return "Notification";
        case LogLevel::Warning:      return "Warning";
        case LogLevel::Error:        return "Error";
        case LogLevel::Critical:     return "Critical";
    }
    return "Verbose";
}
