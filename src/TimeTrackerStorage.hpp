#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

struct StoredTimeEntry
{
    int id{};
    std::int64_t start{};
    std::int64_t end{};
    std::string comment;

    bool operator==(const StoredTimeEntry&) const = default;
};

// Headless persistence boundary for TimeTracker.  Keeping the SQLite connection
// open also makes ":memory:" databases useful in tests and avoids interpolating
// user-provided comments into SQL.
class TimeTrackerStorage
{
public:
    explicit TimeTrackerStorage(const std::filesystem::path& database_path);
    ~TimeTrackerStorage();

    TimeTrackerStorage(const TimeTrackerStorage&) = delete;
    TimeTrackerStorage& operator=(const TimeTrackerStorage&) = delete;

    [[nodiscard]] bool IsOpen() const { return m_db != nullptr; }
    [[nodiscard]] const std::string& LastError() const { return m_lastError; }

    [[nodiscard]] std::optional<int> Insert(std::int64_t start, std::int64_t end, const std::string& comment);
    [[nodiscard]] bool Update(int id, std::int64_t start, std::int64_t end, const std::string& comment);
    [[nodiscard]] bool Remove(int id);
    [[nodiscard]] std::vector<StoredTimeEntry> LoadRange(std::int64_t first_start, std::int64_t last_start);

    // Used by imports and tests. A bad row rolls back the complete replacement.
    [[nodiscard]] bool ReplaceAll(const std::vector<StoredTimeEntry>& entries);

private:
    [[nodiscard]] bool Execute(const char* sql);
    void SetError(const char* operation);

    sqlite3* m_db = nullptr;
    std::string m_lastError;
};
