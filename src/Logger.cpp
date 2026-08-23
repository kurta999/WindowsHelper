#include "Logger.hpp"

#include <boost/algorithm/string.hpp>

#include <array>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <utility>
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"

constexpr const char* LOG_FILENAME = "./logfile.txt";

namespace
{
/* One table for both directions. Two independent if-chains used to encode the
   same mapping, so a level could be parsed and then printed as something else. */
constexpr std::array<std::pair<LogLevel, std::string_view>, 7> kLogLevelNames{{
    {LogLevel::Debug, "Debug"},
    {LogLevel::Verbose, "Verbose"},
    {LogLevel::Normal, "Normal"},
    {LogLevel::Notification, "Notification"},
    {LogLevel::Warning, "Warning"},
    {LogLevel::Error, "Error"},
    {LogLevel::Critical, "Critical"},
}};
}

Logger::Logger()
{
    fLog.open(LOG_FILENAME, std::ofstream::binary);
    assert(fLog);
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

void Logger::LoadSettingsFrom(SettingsReader& reader, std::string_view section)
{
	const std::string block(section);
	SetLogLevelAsString(reader.Required(block, "DefaultLogLevel"));
	SetLogFilters(reader.Required(block, "LogFilters"));
}

void Logger::WriteSettingsTo(SettingsWriter& writer) const
{
	writer.Key("DefaultLogLevel", GetLogLevelAsString())
		.Key("LogFilters", GetLogFilters());
}

void Logger::SetLogLevelAsString(const std::string& level)
{
	m_DefaultLogLevel = StringToLogLevel(level);
}

const std::string Logger::GetLogLevelAsString() const
{
	const std::string ret = LogLevelToString(m_DefaultLogLevel);
	return ret;
}

void Logger::SetLogFilters(const std::string& filter_list)
{
	m_LogFilters.clear();
	std::vector<std::string> filters;
	boost::split(filters, filter_list, [](char input) { return input == '|'; }, boost::algorithm::token_compress_on);
	if(!filters.empty())
	{
		for(auto& i : filters)
		{
			if(i.empty()) continue;
			m_LogFilters.push_back(i);
		}
	}
}

std::string Logger::GetLogFilters() const
{
	std::string ret;
	for(auto& i : m_LogFilters)
	{
		ret += i + "|";
	}

	if(!ret.empty() && ret.back() == '|')
		ret.pop_back();
	return ret;
}

bool Logger::SearchInLogFile(std::string_view filter, std::string_view log_level)
{
	std::ifstream in(LOG_FILENAME);
	if(!in)
	{
		LOG(LogLevel::Error, "Failed to open log file ({}) for search", LOG_FILENAME);
		return false;
	}
	std::scoped_lock helper_lock(m_helperMutex);
	if(!m_helper)
	{
		LOG(LogLevel::Error, "m_helper is nullptr");
		return false;
	}

	m_helper->ClearEntries();
	std::string line;
	while(std::getline(in, line, '\n'))  /* "2022.08.12.591 15:54:00 [Warning] [CorsairHid.cpp:59 - CorsairHid::ExecuteInitSequence] 5 \n" */
	{
		int year, month, day, hour, minute, second, millisecond;
		char level[32] = {};
		char cppfile[64] = {};
		int linenumber;
		char funcname[256] = {};
		char logstr[512] = {};
		int ret = sscanf(line.c_str(), "%d.%d.%d %d:%d:%d.%d [%31[^]]] [%63[^:]:%d - %255[^]]] %511[^\n]",
			&year, &month, &day, &hour, &minute, &second, &millisecond, level, cppfile, &linenumber, funcname, logstr);
		if(ret == 12)
		{
			std::string_view logline(logstr);
			std::string_view levelline(level);

			if(!filter.empty() && boost::algorithm::ifind_first(logline, filter).begin() == logline.end()) continue;  /* Skip if no match */
			if(!log_level.empty() && boost::algorithm::ifind_first(levelline, log_level).begin() == levelline.end()) continue;  /* Skip if no match */
			m_helper->AppendLog(cppfile, line);
		}
	}
	return true;
}

void Logger::AppendPreinitedEntries()
{
	/* A registered helper is what "the log view exists" means here. Looking the
	   frame up as well only re-asked the same question through the GUI. */
	std::scoped_lock helper_lock(m_helperMutex);
	if(!m_helper)
		return;

	std::unique_lock lock(m_mutex);
	for(auto& i : preinit_entries)
	{
		if(!i.message.empty())
			m_helper->AppendLog(i.file, i.message, true);
	}
	preinit_entries.clear();
}

void Logger::Tick()
{
	AppendPreinitedEntries();
}

LogLevel Logger::StringToLogLevel(const std::string& level)
{
	for(const auto& [value, name] : kLogLevelNames)
	{
		if(boost::algorithm::icontains(level, name))
			return value;
	}
	LOG(LogLevel::Error, "Invalid log level: {}", level);
	return LogLevel::Verbose;
}

std::string Logger::LogLevelToString(LogLevel level) const
{
	for(const auto& [value, name] : kLogLevelNames)
	{
		if(value == level)
			return std::string(name);
	}
	LOG(LogLevel::Error, "Invalid log level: {}", static_cast<int>(level));
	return "Verbose";
}
