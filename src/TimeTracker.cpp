#include "pch.hpp"

namespace {
    constexpr int64_t      SecondsPerDay = 86400;

    int64_t secondsSinceEpoch(const boost::posix_time::ptime& time)
    {
        namespace bpt = boost::posix_time;
        const bpt::ptime epoch = bpt::from_time_t(0);
        return (time - epoch).total_seconds();
    }
}

TimeTracker::TimeTracker(std::filesystem::path database_path) :
    m_databasePath(std::move(database_path))
{

}

TimeTracker::~TimeTracker()
{
    m_destructing = true;
}

void TimeTracker::Init()
{
    m_storage = std::make_unique<TimeTrackerStorage>(m_databasePath);
    if(!m_storage->IsOpen())
    {
        LOG(LogLevel::Critical, "Failed to open the time tracker database: {}", m_storage->LastError());
        return;
    }

    today = boost::posix_time::second_clock::local_time().date();
    int current_year = today.year();
    int current_month = today.month();
    m_Year = current_year;
    m_Month = current_month;

    m_Entries.clear();
    LoadEntriesForOneMonth(current_year, current_month);
    SerializeEntriesForOneMonth(current_year, current_month);
}

void TimeTracker::LoadEntries(int year, int month)
{
    m_Entries.clear();
    LoadEntriesForOneMonth(year, month);
    SerializeEntriesForOneMonth(year, month);
}

void TimeTracker::LoadEntriesForOneMonth(int year, int month)
{
    boost::gregorian::date first_day(year, month, 1);
    boost::gregorian::date last_day = first_day.end_of_month();

    boost::posix_time::ptime epoch(boost::gregorian::date(1970, 1, 1));
    int64_t first_timestamp = (first_day - epoch.date()).days() * SecondsPerDay;
    int64_t last_timestamp  = (last_day  - epoch.date()).days() * SecondsPerDay + (SecondsPerDay - 1);

    if(!m_storage || !m_storage->IsOpen())
    {
        LOG(LogLevel::Critical, "Failed to open the database for time tracker!");
        return;
    }
    for(const auto& row : m_storage->LoadRange(first_timestamp, last_timestamp))
    {
        AddEntry(epoch + boost::posix_time::seconds(row.start),
                 epoch + boost::posix_time::seconds(row.end), row.comment, row.id);
    }
    SerializeEntriesForOneMonth(year, month);
}

void TimeTracker::LoadGroups()
{
    // Not yet implemented
}

void TimeTracker::UpdateEntries()
{
    SerializeEntriesForOneMonth(m_Year, m_Month);
}

void TimeTracker::SerializeEntriesForOneMonth(int year, int month)
{
    boost::gregorian::date date(year, month, 1);
    boost::posix_time::ptime month_start(date);
    int offset = CalculateMapDateOffset(month_start);
    auto it = m_Entries.find(offset);
    if (it == m_Entries.end())
        return;

    it->second->serialized_entries.clear();
    it->second->total_worktime = 0;

    // First pass: group entries by day and compute overlap flags
    std::map<int, boost::posix_time::time_duration> day_totals;
    std::vector<time_tracker_logic::Interval> intervals;
    intervals.reserve(it->second->entries.size());
    for (auto& entry : it->second->entries)
    {
        intervals.push_back({secondsSinceEpoch(entry->start), secondsSinceEpoch(entry->end)});
    }

    const auto overlaps = time_tracker_logic::DetectOverlaps(intervals);
    for(size_t index = 0; index < it->second->entries.size(); ++index)
    {
        it->second->entries[index]->is_overlap = overlaps[index];
    }

    // Second pass: accumulate non-overlapping durations per day
    for (auto& entry : it->second->entries)
    {
        const auto duration = entry->end - entry->start;
        if (!entry->is_overlap && duration.is_positive())
            day_totals[entry->start.date().day().as_number()] += duration;
    }

    // Third pass: build serialized view
    std::set<int> processed_days;
    bool is_white = true;
    boost::gregorian::date current_date;
    for (auto& entry : it->second->entries)
    {
        const boost::gregorian::date entry_date = entry->start.date();
        bool is_set_date = false;

        if (entry_date != current_date)
        {
            is_set_date = true;
            current_date = entry_date;
            is_white = !is_white;
        }

        auto serialized_entry = std::make_unique<TimeEntrySerialized>(
            entry->start.time_of_day(), entry->end.time_of_day(), entry->end - entry->start, entry.get());

        if (is_set_date)
            serialized_entry->date = entry_date;

        serialized_entry->is_white = is_white;
        if (serialized_entry->start > serialized_entry->end)
            serialized_entry->is_time_bad = true;

        const int day_number = entry_date.day();
        if (!processed_days.contains(day_number) && !entry->is_overlap)
        {
            serialized_entry->total_duration_per_day = day_totals[day_number];
            it->second->total_worktime += serialized_entry->total_duration_per_day.total_seconds();
            processed_days.insert(day_number);
        }
        else
        {
            serialized_entry->total_duration_per_day = boost::posix_time::time_duration();
        }

        it->second->serialized_entries[day_number].push_back(std::move(serialized_entry));
    }
}

TimeEntry* TimeTracker::AddEntry(boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment, int sqlid)
{
    if(!m_storage || !m_storage->IsOpen())
    {
        LOG(LogLevel::Critical, "Failed to open the database for time tracker!");
        return nullptr;
    }

    if (sqlid == 0)
    {
        const auto inserted_id = m_storage->Insert(secondsSinceEpoch(start), 0, comment);
        if(!inserted_id)
        {
            LOG(LogLevel::Error, "Failed to insert time entry: {}", m_storage->LastError());
            return nullptr;
        }
        m_LastId = *inserted_id;
        sqlid = m_LastId;
    }

    std::unique_ptr<TimeEntry> entry = std::make_unique<TimeEntry>(start, end, comment, sqlid);

    int map_key = CalculateMapDateOffset(start);
    DBG("Adding entry with map key: %d\n", map_key);
    auto [it, inserted] = m_Entries.try_emplace(map_key, std::make_unique<MonthlyTimeEntry>());

    it->second->entries.push_back(std::move(entry));
    auto ret = it->second->entries.back().get();
    return ret;
}

void TimeTracker::EditEntry(TimeEntry* entry, boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment)
{
	if (entry == nullptr)
		return;
	if(!m_storage || !m_storage->IsOpen())
	{
		LOG(LogLevel::Critical, "Failed to open the database for time tracker!");
		return;
	}
	if(!m_storage->Update(entry->sql_id, secondsSinceEpoch(start), secondsSinceEpoch(end), comment))
    {
        LOG(LogLevel::Error, "Failed to edit time entry: {}", m_storage->LastError());
        return;
    }
	entry->start = start;
	entry->end = end;
	entry->desc = comment;
}

void TimeTracker::SaveEntry(TimeEntry* entry)
{
	if (entry == nullptr)
		return;
	if(!m_storage || !m_storage->IsOpen())
	{
		LOG(LogLevel::Critical, "Failed to open the database for time tracker!");
		return;
	}
    if(!m_storage->Update(entry->sql_id, secondsSinceEpoch(entry->start), secondsSinceEpoch(entry->end), entry->desc))
        LOG(LogLevel::Error, "Failed to save time entry: {}", m_storage->LastError());
}

void TimeTracker::RemoveEntry(TimeEntry* entry)
{
	if (entry == nullptr)
		return;
	if(!m_storage || !m_storage->IsOpen())
	{
		LOG(LogLevel::Critical, "Failed to open the database for time tracker!");
		return;
	}
	if(!m_storage->Remove(entry->sql_id))
    {
        LOG(LogLevel::Error, "Failed to remove time entry: {}", m_storage->LastError());
        return;
    }
	int map_key = CalculateMapDateOffset(entry->start);
	auto it = m_Entries.find(map_key);
	if (it != m_Entries.end())
	{
		auto& entries = it->second->entries;
		entries.erase(std::remove_if(entries.begin(), entries.end(),
			[entry](const std::unique_ptr<TimeEntry>& e) { return e.get() == entry; }), entries.end());
	}
}

int TimeTracker::CalculateMapDateOffset(const boost::posix_time::ptime& start)
{
    const boost::gregorian::date date = start.date();
    return date.year() * 100 + date.month();
}
