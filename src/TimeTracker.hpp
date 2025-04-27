#pragma once

#include "utils/CSingleton.hpp"
#include <atomic>
#include <condition_variable>
#include <string>
#include <map>

#include "IDatabase.hpp" 

class TimeEntry
{
public:
    TimeEntry(boost::posix_time::ptime _start, boost::posix_time::ptime _end, const std::string& desc_, int sql_id_) :
        start(_start), end(_end), desc(desc_), sql_id(sql_id_)
    {

    }

    boost::posix_time::ptime start;
    boost::posix_time::ptime end;
    std::string desc;
    int sql_id;
};

class MonthlyTimeEntry
{
public:
    MonthlyTimeEntry() = default;

    int total_hours{ 0 };

    std::vector<std::unique_ptr<TimeEntry>> entries;
};

class TimeTracker
{
public:
    TimeTracker();
    ~TimeTracker();

    // !\brief Initialize sensors
    void Init();

    void LoadEntriesForOneMonth(int year, int month);

    TimeEntry* AddEntry(boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment = "", int sqlid = 0);
	void EditEntry(TimeEntry* entry, boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment = "");
    void SaveEntry(TimeEntry* entry);
    void RemoveEntry(TimeEntry* entry);

    std::map<int, std::unique_ptr<MonthlyTimeEntry>>& GetEntries() { return m_Entries; }

	void SetHourlyRate(int rate) { hourly_rate = rate; }
	int GetHourlyRate() { return hourly_rate; }

private:
    int CalculateMapDateOffset(boost::posix_time::ptime start);

    void Query_OneMonth(std::unique_ptr<Result>& result, std::any param);

    std::map<int, std::unique_ptr<MonthlyTimeEntry>> m_Entries;  /* [year + month] = MonthlyTimeEntry */

    // !\brief Pointer to database
    std::unique_ptr<IDatabase> m_db{ nullptr };

    // !\brief Future for executing async database read for graph generation
    std::future<void> m_graph_future;

    int hourly_rate = 10;

    int m_LastId = 0;

    bool m_destructing = false;
};