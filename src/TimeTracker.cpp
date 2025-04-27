#include "pch.hpp"

#include "pch.hpp"

constexpr const char* db_name = "time_db.db";

uint64_t secondsSinceEpoch(const boost::posix_time::ptime& time)
{
    namespace bpt = boost::posix_time;
    const bpt::ptime epoch = bpt::from_time_t(0);
    bpt::time_duration duration = time - epoch;
    return duration.total_seconds();
}

TimeTracker::TimeTracker()
{

}

TimeTracker::~TimeTracker()
{
    m_destructing = true;
}

void TimeTracker::Init()
{
    m_db = std::make_unique<Sqlite3Database>();
    //AddEntry(boost::posix_time::second_clock::local_time(), "fasz");
    
    boost::gregorian::date today = boost::posix_time::second_clock::local_time().date();
    int current_year = today.year();
    int current_month = today.month();

    LoadEntriesForOneMonth(current_year, current_month);
}

void TimeTracker::LoadEntriesForOneMonth(int year, int month)
{
    // Get first and last day of the given month
    boost::gregorian::date first_day(year, month, 1);
    boost::gregorian::date last_day = first_day.end_of_month();

    // Convert to UNIX timestamps
    boost::posix_time::ptime epoch(boost::gregorian::date(1970, 1, 1));
    int first_timestamp = (first_day - epoch.date()).days() * 86400; // Start of month (00:00:00)
    int last_timestamp = (last_day - epoch.date()).days() * 86400 + 86399; // End of last day (23:59:59)

    // Format SQL query using std::format (C++20)
    std::string sql = std::format("SELECT id, start, end, comment FROM time_table WHERE start >= {} AND start <= {} ORDER BY start ASC;", first_timestamp, last_timestamp);

    DBStream db_stream(db_name, m_db);
    if (!db_stream)
    {
        LOG(LogLevel::Critical, "Failed to open the database for measurements!");
        return;
    }

    db_stream.SendQueryAndFetch(sql, std::bind(&TimeTracker::Query_OneMonth, this, std::placeholders::_1, std::placeholders::_2), 0);
}

TimeEntry* TimeTracker::AddEntry(boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment, int sqlid)
{
    DBStream db_stream(db_name, m_db);
    if (!db_stream)
    {
        LOG(LogLevel::Critical, "Failed to open the database for measurements!");
        return nullptr;
    }

    if (sqlid == 0)
    {
        char table_query[] = "CREATE TABLE IF NOT EXISTS time_table(\
id integer primary key,\
start   INT NOT NULL,\
end     INT     NOT NULL,\
comment VARCHAR(256)  NOT NULL);";
        db_stream.ExecuteQuery(table_query);
        const std::string query = std::format("INSERT INTO time_table(start, end, comment) VALUES({}, 0, '{}')", secondsSinceEpoch(start), comment);
        m_LastId = db_stream.ExecuteQueryAndGetLastId(query);
        sqlid = m_LastId;
    }
    else
    {

    }

    std::unique_ptr<TimeEntry> entry = std::make_unique<TimeEntry>(start, end, comment, sqlid);

    int map_key = CalculateMapDateOffset(start);
    auto [it, inserted] = m_Entries.try_emplace(map_key, std::make_unique<MonthlyTimeEntry>());

    it->second->entries.push_back(std::move(entry));
    return it->second->entries.back().get();
}

void TimeTracker::EditEntry(TimeEntry* entry, boost::posix_time::ptime start, boost::posix_time::ptime end, const std::string& comment)
{
	if (entry == nullptr)
		return;
	DBStream db_stream(db_name, m_db);
	if (!db_stream)
	{
		LOG(LogLevel::Critical, "Failed to open the database for measurements!");
		return;
	}
	std::string query = std::format("UPDATE time_table SET start = {}, end = {}, comment = '{}' WHERE id = {}",
		secondsSinceEpoch(start), secondsSinceEpoch(end), comment, entry->sql_id);
	db_stream.ExecuteQuery(query);
	entry->start = start;
	entry->end = end;
	entry->desc = comment;
}

void TimeTracker::SaveEntry(TimeEntry* entry)
{
	if (entry == nullptr)
		return;
	DBStream db_stream(db_name, m_db);
	if (!db_stream)
	{
		LOG(LogLevel::Critical, "Failed to open the database for measurements!");
		return;
	}
    std::string query = std::format("UPDATE time_table SET start = {}, end = {}, comment = '{}' WHERE id = {}",
        secondsSinceEpoch(entry->start), secondsSinceEpoch(entry->end), entry->desc, entry->sql_id);
    db_stream.ExecuteQuery(query);
}

void TimeTracker::RemoveEntry(TimeEntry* entry)
{
	if (entry == nullptr)
		return;
	DBStream db_stream(db_name, m_db);
	if (!db_stream)
	{
		LOG(LogLevel::Critical, "Failed to open the database for measurements!");
		return;
	}
	std::string query = std::format("DELETE FROM time_table WHERE id = {}", entry->sql_id);
	db_stream.ExecuteQuery(query);
	int map_key = CalculateMapDateOffset(entry->start);
	auto it = m_Entries.find(map_key);
	if (it != m_Entries.end())
	{
		auto& entries = it->second->entries;
		entries.erase(std::remove_if(entries.begin(), entries.end(),
			[entry](const std::unique_ptr<TimeEntry>& e) { return e.get() == entry; }), entries.end());
	}
}

int TimeTracker::CalculateMapDateOffset(boost::posix_time::ptime start)
{
    boost::gregorian::date date = start.date();  // Extract the date part
    int year = date.year();
    int month = date.month();

    return year * 100 + month;  // Format as YYYYMM
}

void TimeTracker::Query_OneMonth(std::unique_ptr<Result>& result, std::any param)
{
    int cols = result->GetColumnCount();
    while (!m_destructing)
    {
        bool is_ok = result->StepNext();
        if (!is_ok)
            break;

        int id = result->GetColumnInt(0);
        int start = result->GetColumnInt(1);
        int end = result->GetColumnInt(2);
        const uint8_t* desc = result->GetColumnText(3);

        std::string desc_str;
        if(desc != NULL)
			desc_str = std::string((const char*)desc);
		AddEntry(boost::posix_time::from_time_t(start), boost::posix_time::from_time_t(end), desc_str, id);
    }
}
