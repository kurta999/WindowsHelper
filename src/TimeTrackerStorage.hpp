#pragma once

#include "interface/ITimeTrackerStorage.hpp"
#include "TimeTrackerBilling.hpp"

#include <filesystem>

struct sqlite3;

// Headless persistence boundary for TimeTracker.  Keeping the SQLite connection
// open also makes ":memory:" databases useful in tests and avoids interpolating
// user-provided comments into SQL.
class TimeTrackerStorage final : public ITimeTrackerStorage, public time_tracker_billing::Storage
{
public:
    explicit TimeTrackerStorage(const std::filesystem::path& database_path);
    ~TimeTrackerStorage() override;

    TimeTrackerStorage(const TimeTrackerStorage&) = delete;
    TimeTrackerStorage& operator=(const TimeTrackerStorage&) = delete;

    [[nodiscard]] bool IsOpen() const override { return m_db != nullptr; }
    [[nodiscard]] const std::string& LastError() const override { return m_lastError; }
    [[nodiscard]] time_tracker_billing::Storage* Billing() override { return this; }

    [[nodiscard]] std::optional<int> Insert(
        std::int64_t start, std::int64_t end, const std::string& comment, std::optional<int> project_id = {}) override;
    [[nodiscard]] bool Update(
        int id, std::int64_t start, std::int64_t end, const std::string& comment) override;
    [[nodiscard]] bool Remove(int id) override;
    [[nodiscard]] std::vector<StoredTimeEntry> LoadRange(
        std::int64_t first_start, std::int64_t last_start) override;

    // Used by imports and tests. A bad row rolls back the complete replacement.
    [[nodiscard]] bool ReplaceAll(const std::vector<StoredTimeEntry>& entries);

    using Company = time_tracker_billing::Company;
    using Project = time_tracker_billing::Project;
    using Supplier = time_tracker_billing::Supplier;
    using ReportEntry = time_tracker_billing::ReportEntry;
    using IssuedInvoice = time_tracker_billing::IssuedInvoice;
    [[nodiscard]] std::optional<std::vector<Company>> Companies() override;
    [[nodiscard]] std::optional<std::vector<Project>> Projects() override;
    [[nodiscard]] bool SaveCompany(const Company& company) override;
    [[nodiscard]] bool SaveProject(const Project& project) override;
    [[nodiscard]] std::optional<Supplier> BillingSupplier() override;
    [[nodiscard]] bool SaveSupplier(const Supplier& supplier) override;
    [[nodiscard]] std::optional<std::vector<ReportEntry>> Report(const time_tracker_billing::ReportFilter& filter) override;
    [[nodiscard]] bool Assign(const std::vector<int>& entry_ids, std::optional<int> project_id) override;
    [[nodiscard]] bool Issue(const time_tracker_billing::Invoice& invoice) override;
    [[nodiscard]] std::optional<std::vector<IssuedInvoice>> Invoices() override;

private:
    [[nodiscard]] bool MigrateBilling();
    [[nodiscard]] bool FinishTransaction(bool success);
    [[nodiscard]] bool Execute(const char* sql);
    void SetError(const char* operation);

    sqlite3* m_db = nullptr;
    std::string m_lastError;
};
