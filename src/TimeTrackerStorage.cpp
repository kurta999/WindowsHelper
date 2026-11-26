#include "TimeTrackerStorage.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace
{
class Statement
{
public:
    Statement(sqlite3* db, const char* sql)
    {
        if(db && sqlite3_prepare_v2(db, sql, -1, &m_stmt, nullptr) != SQLITE_OK)
            m_stmt = nullptr;
    }

    ~Statement()
    {
        if(m_stmt)
            sqlite3_finalize(m_stmt);
    }

    sqlite3_stmt* Get() const { return m_stmt; }
    explicit operator bool() const { return m_stmt != nullptr; }
    bool Bind(int index, std::int64_t value) const { return sqlite3_bind_int64(m_stmt, index, value) == SQLITE_OK; }
    bool Bind(int index, const std::string& value) const
    {
        return sqlite3_bind_text(m_stmt, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK;
    }
    bool Bind(int index, std::optional<int> value) const
    {
        return value ? Bind(index, *value) : sqlite3_bind_null(m_stmt, index) == SQLITE_OK;
    }
    bool Bind(int index, int value) const { return Bind(index, static_cast<std::int64_t>(value)); }
    int Int(int col) const { return sqlite3_column_int(m_stmt, col); }
    std::int64_t Wide(int col) const { return sqlite3_column_int64(m_stmt, col); }
    std::optional<int> OptionalInt(int col) const
    {
        return sqlite3_column_type(m_stmt, col) == SQLITE_NULL ? std::nullopt : std::optional{Int(col)};
    }
    std::string Text(int col) const
    {
        const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(m_stmt, col));
        return value ? std::string(value, sqlite3_column_bytes(m_stmt, col)) : std::string{};
    }
    int Step() const { return sqlite3_step(m_stmt); }

private:
    sqlite3_stmt* m_stmt = nullptr;
};

bool BindEntry(const Statement& statement, const StoredTimeEntry& entry, bool include_id)
{
    int index = 1;
    if(include_id && !statement.Bind(index++, entry.id))
        return false;
    return statement.Bind(index++, entry.start) && statement.Bind(index++, entry.end) &&
           statement.Bind(index++, entry.comment) && statement.Bind(index, entry.project_id);
}
}

TimeTrackerStorage::TimeTrackerStorage(const std::filesystem::path& database_path)
{
    const auto path = database_path.string();
    if(sqlite3_open(path.c_str(), &m_db) != SQLITE_OK)
    {
        SetError("open");
        if(m_db)
            sqlite3_close(m_db);
        m_db = nullptr;
        return;
    }

    // Deliberately do not constrain end >= start: legacy/incomplete rows and
    // temporarily invalid GUI edits must remain loadable so the UI can flag and
    // repair them later.
    if(!Execute("CREATE TABLE IF NOT EXISTS time_table("
                "id INTEGER PRIMARY KEY,"
                "start INTEGER NOT NULL,"
                "end INTEGER NOT NULL,"
                "comment TEXT NOT NULL);") || !MigrateBilling())
    {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

TimeTrackerStorage::~TimeTrackerStorage()
{
    if(m_db)
        sqlite3_close(m_db);
}

std::optional<int> TimeTrackerStorage::Insert(std::int64_t start, std::int64_t end, const std::string& comment,
    std::optional<int> project_id)
{
    if(!m_db)
        return std::nullopt;

    Statement statement(m_db, "INSERT INTO time_table(start, end, comment, project_id) VALUES(?, ?, ?, ?);");
    const StoredTimeEntry entry{0, start, end, comment, project_id};
    if(!statement || !BindEntry(statement, entry, false) || statement.Step() != SQLITE_DONE)
    {
        SetError("insert");
        return std::nullopt;
    }

    const sqlite3_int64 id = sqlite3_last_insert_rowid(m_db);
    if(id > std::numeric_limits<int>::max())
    {
        m_lastError = "insert: row id is outside the supported range";
        return std::nullopt;
    }
    return static_cast<int>(id);
}

bool TimeTrackerStorage::Update(int id, std::int64_t start, std::int64_t end, const std::string& comment)
{
    if(!m_db)
        return false;

    Statement statement(m_db, "UPDATE time_table SET start = ?, end = ?, comment = ? WHERE id = ?;");
    if(!statement ||
       sqlite3_bind_int64(statement.Get(), 1, start) != SQLITE_OK ||
       sqlite3_bind_int64(statement.Get(), 2, end) != SQLITE_OK ||
       sqlite3_bind_text(statement.Get(), 3, comment.c_str(), static_cast<int>(comment.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
       sqlite3_bind_int(statement.Get(), 4, id) != SQLITE_OK ||
       sqlite3_step(statement.Get()) != SQLITE_DONE)
    {
        SetError("update");
        return false;
    }
    return sqlite3_changes(m_db) == 1;
}

bool TimeTrackerStorage::Remove(int id)
{
    if(!m_db)
        return false;

    Statement statement(m_db, "DELETE FROM time_table WHERE id = ?;");
    if(!statement || sqlite3_bind_int(statement.Get(), 1, id) != SQLITE_OK ||
       sqlite3_step(statement.Get()) != SQLITE_DONE)
    {
        SetError("delete");
        return false;
    }
    return sqlite3_changes(m_db) == 1;
}

std::vector<StoredTimeEntry> TimeTrackerStorage::LoadRange(std::int64_t first_start, std::int64_t last_start)
{
    std::vector<StoredTimeEntry> entries;
    if(!m_db)
        return entries;

    Statement statement(m_db,
        "SELECT id, start, end, comment, project_id FROM time_table "
        "WHERE start >= ? AND start <= ? ORDER BY start ASC, id ASC;");
    if(!statement ||
       sqlite3_bind_int64(statement.Get(), 1, first_start) != SQLITE_OK ||
       sqlite3_bind_int64(statement.Get(), 2, last_start) != SQLITE_OK)
    {
        SetError("select");
        return entries;
    }

    int result = SQLITE_ROW;
    while((result = sqlite3_step(statement.Get())) == SQLITE_ROW)
    {
        entries.push_back({statement.Int(0), statement.Wide(1), statement.Wide(2), statement.Text(3),
            statement.OptionalInt(4)});
    }
    if(result != SQLITE_DONE)
        SetError("select");
    return entries;
}

bool TimeTrackerStorage::ReplaceAll(const std::vector<StoredTimeEntry>& entries)
{
    if(!m_db || !Execute("BEGIN IMMEDIATE TRANSACTION;"))
        return false;

    bool ok = Execute("DELETE FROM time_table;");
    Statement statement(m_db, "INSERT INTO time_table(id, start, end, comment, project_id) VALUES(?, ?, ?, ?, ?);");
    for(const auto& entry : entries)
    {
        if(!ok || !statement || !BindEntry(statement, entry, true) ||
           sqlite3_step(statement.Get()) != SQLITE_DONE)
        {
            SetError("replace");
            ok = false;
            break;
        }
        sqlite3_reset(statement.Get());
        sqlite3_clear_bindings(statement.Get());
    }

    return FinishTransaction(ok);
}

bool TimeTrackerStorage::MigrateBilling()
{
    if(!Execute("PRAGMA foreign_keys=ON;") || !Execute("BEGIN IMMEDIATE;"))
        return false;
    bool ok = Execute(R"sql(
        CREATE TABLE IF NOT EXISTS tracker_company(
            id INTEGER PRIMARY KEY, name TEXT NOT NULL COLLATE NOCASE UNIQUE,
            address TEXT NOT NULL, email TEXT NOT NULL, vat_id TEXT NOT NULL,
            rate INTEGER NOT NULL CHECK(rate BETWEEN 0 AND 99999999), currency TEXT NOT NULL,
            payment_days INTEGER NOT NULL CHECK(payment_days BETWEEN 0 AND 365),
            vat INTEGER NOT NULL CHECK(vat BETWEEN 0 AND 10000), archived INTEGER NOT NULL);
        CREATE TABLE IF NOT EXISTS tracker_project(
            id INTEGER PRIMARY KEY, company_id INTEGER NOT NULL REFERENCES tracker_company(id),
            name TEXT NOT NULL COLLATE NOCASE, rate INTEGER CHECK(rate BETWEEN 0 AND 99999999),
            archived INTEGER NOT NULL DEFAULT 0, UNIQUE(company_id, name));
        CREATE TABLE IF NOT EXISTS tracker_supplier(
            id INTEGER PRIMARY KEY CHECK(id=1), name TEXT NOT NULL, address TEXT NOT NULL,
            business_id TEXT NOT NULL, tax_id TEXT NOT NULL, vat_id TEXT NOT NULL,
            email TEXT NOT NULL, phone TEXT NOT NULL, bank TEXT NOT NULL, iban TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS tracker_invoice(
            id INTEGER PRIMARY KEY, company_id INTEGER NOT NULL REFERENCES tracker_company(id),
            number TEXT NOT NULL COLLATE NOCASE UNIQUE, company TEXT NOT NULL,
            invoice_date TEXT NOT NULL, supply_date TEXT NOT NULL, due_date TEXT NOT NULL, html TEXT NOT NULL);
        CREATE TABLE IF NOT EXISTS tracker_invoice_entry(
            entry_id INTEGER PRIMARY KEY REFERENCES time_table(id),
            invoice_id INTEGER NOT NULL REFERENCES tracker_invoice(id));
        CREATE INDEX IF NOT EXISTS tracker_time_start ON time_table(start);
        CREATE INDEX IF NOT EXISTS tracker_time_end ON time_table(end);
        CREATE TRIGGER IF NOT EXISTS tracker_lock_billed_entry BEFORE UPDATE ON time_table
        WHEN EXISTS(SELECT 1 FROM tracker_invoice_entry WHERE entry_id=OLD.id)
        BEGIN SELECT RAISE(ABORT, 'Issued invoice entries cannot be edited'); END;
        CREATE TRIGGER IF NOT EXISTS tracker_keep_billed_entry BEFORE DELETE ON time_table
        WHEN EXISTS(SELECT 1 FROM tracker_invoice_entry WHERE entry_id=OLD.id)
        BEGIN SELECT RAISE(ABORT, 'Issued invoice entries cannot be deleted'); END;
    )sql");
    if(ok && sqlite3_table_column_metadata(m_db, nullptr, "time_table", "project_id",
            nullptr, nullptr, nullptr, nullptr, nullptr) != SQLITE_OK)
        ok = Execute("ALTER TABLE time_table ADD COLUMN project_id INTEGER REFERENCES tracker_project(id);");
    return FinishTransaction(ok);
}

std::optional<std::vector<TimeTrackerStorage::Company>> TimeTrackerStorage::Companies()
{
    const Statement statement(m_db, "SELECT id,name,address,email,vat_id,rate,currency,payment_days,vat,archived "
        "FROM tracker_company ORDER BY name,id;");
    if(statement)
    {
        std::vector<Company> result;
        int status;
        while((status = statement.Step()) == SQLITE_ROW)
            result.push_back({statement.Int(0), statement.Text(1), statement.Text(2), statement.Text(3),
                statement.Text(4), statement.Int(5), statement.Text(6), statement.Int(7), statement.Int(8),
                statement.Int(9) != 0});
        if(status == SQLITE_DONE)
            return result;
    }
    SetError("load companies");
    return {};
}

std::optional<std::vector<TimeTrackerStorage::Project>> TimeTrackerStorage::Projects()
{
    const Statement statement(m_db, "SELECT id,company_id,name,rate,archived FROM tracker_project ORDER BY name,id;");
    if(statement)
    {
        std::vector<Project> result;
        int status;
        while((status = statement.Step()) == SQLITE_ROW)
            result.push_back({statement.Int(0), statement.Int(1), statement.Text(2), statement.OptionalInt(3),
                statement.Int(4) != 0});
        if(status == SQLITE_DONE)
            return result;
    }
    SetError("load projects");
    return {};
}

bool TimeTrackerStorage::SaveCompany(const Company& company)
{
    if(!Execute("BEGIN IMMEDIATE;"))
        return false;
    const Statement statement(m_db, company.id
        ? "UPDATE tracker_company SET name=?1,address=?2,email=?3,vat_id=?4,rate=?5,currency=?6,"
          "payment_days=?7,vat=?8,archived=?9 WHERE id=?10;"
        : "INSERT INTO tracker_company(name,address,email,vat_id,rate,currency,payment_days,vat,archived)"
          " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9);");
    bool ok = statement && statement.Bind(1, company.name) && statement.Bind(2, company.address) &&
        statement.Bind(3, company.email) && statement.Bind(4, company.vat_id) && statement.Bind(5, company.rate_cents) &&
        statement.Bind(6, company.currency) && statement.Bind(7, company.payment_days) &&
        statement.Bind(8, company.vat_basis_points) && statement.Bind(9, company.archived) &&
        (!company.id || statement.Bind(10, company.id)) && statement.Step() == SQLITE_DONE &&
        sqlite3_changes(m_db) == 1;
    if(ok && !company.id)
    {
        const auto id = sqlite3_last_insert_rowid(m_db);
        const Statement general(m_db, "INSERT INTO tracker_project(company_id,name) VALUES(?,'General');");
        ok = general && general.Bind(1, static_cast<std::int64_t>(id)) && general.Step() == SQLITE_DONE;
    }
    if(!ok)
        SetError("save company");
    return FinishTransaction(ok);
}

bool TimeTrackerStorage::SaveProject(const Project& project)
{
    const Statement statement(m_db, project.id
        ? "UPDATE tracker_project SET name=?2,rate=?3,archived=?4 WHERE company_id=?1 AND id=?5;"
        : "INSERT INTO tracker_project(company_id,name,rate,archived) VALUES(?1,?2,?3,?4);");
    if(statement && statement.Bind(1, project.company_id) && statement.Bind(2, project.name) &&
       statement.Bind(3, project.rate_cents) && statement.Bind(4, project.archived) &&
       (!project.id || statement.Bind(5, project.id)) && statement.Step() == SQLITE_DONE &&
       sqlite3_changes(m_db) == 1)
        return true;
    SetError("save project");
    return false;
}

std::optional<TimeTrackerStorage::Supplier> TimeTrackerStorage::BillingSupplier()
{
    const Statement statement(m_db, "SELECT name,address,business_id,tax_id,vat_id,email,phone,bank,iban "
        "FROM tracker_supplier WHERE id=1;");
    if(statement)
    {
        const auto status = statement.Step();
        if(status == SQLITE_DONE)
            return Supplier{};
        if(status == SQLITE_ROW)
            return Supplier{statement.Text(0), statement.Text(1), statement.Text(2), statement.Text(3),
                statement.Text(4), statement.Text(5), statement.Text(6), statement.Text(7), statement.Text(8)};
    }
    SetError("load billing details");
    return {};
}

bool TimeTrackerStorage::SaveSupplier(const Supplier& supplier)
{
    const Statement statement(m_db, "INSERT OR REPLACE INTO tracker_supplier VALUES(1,?,?,?,?,?,?,?,?,?);");
    if(statement && statement.Bind(1, supplier.name) && statement.Bind(2, supplier.address) &&
       statement.Bind(3, supplier.business_id) && statement.Bind(4, supplier.tax_id) &&
       statement.Bind(5, supplier.vat_id) && statement.Bind(6, supplier.email) &&
       statement.Bind(7, supplier.phone) && statement.Bind(8, supplier.bank) &&
       statement.Bind(9, supplier.iban) && statement.Step() == SQLITE_DONE)
        return true;
    SetError("save billing details");
    return false;
}

std::optional<std::vector<TimeTrackerStorage::ReportEntry>> TimeTrackerStorage::Report(
    const time_tracker_billing::ReportFilter& filter)
{
    const Statement statement(m_db, R"sql(
        SELECT e.id, coalesce(c.id,0), coalesce(p.id,0), e.start, e.end, c.name, p.name, e.comment,
            i.number, coalesce(p.rate,c.rate,0),
            EXISTS(SELECT 1 FROM time_table other WHERE other.id<>e.id AND other.start<e.end
                AND other.end>e.start AND other.end>other.start AND e.end>e.start)
        FROM time_table e
        LEFT JOIN tracker_project p ON p.id=e.project_id
        LEFT JOIN tracker_company c ON c.id=p.company_id
        LEFT JOIN tracker_invoice_entry link ON link.entry_id=e.id
        LEFT JOIN tracker_invoice i ON i.id=link.invoice_id
        WHERE e.start BETWEEN ?1 AND ?2 AND (?3 IS NULL OR coalesce(c.id,0)=?3)
            AND (?4 IS NULL OR p.id=?4) AND (NOT ?5 OR link.entry_id IS NULL)
        ORDER BY e.start,e.id;
    )sql");
    if(statement && statement.Bind(1, filter.from) && statement.Bind(2, filter.through) &&
       statement.Bind(3, filter.company_id) && statement.Bind(4, filter.project_id) &&
       statement.Bind(5, filter.uninvoiced_only))
    {
        std::vector<ReportEntry> result;
        int status;
        while((status = statement.Step()) == SQLITE_ROW)
            result.push_back({statement.Int(0), statement.Int(1), statement.Int(2), statement.Wide(3),
                statement.Wide(4), statement.Text(5), statement.Text(6), statement.Text(7), statement.Text(8),
                statement.Int(9), statement.Int(10) != 0});
        if(status == SQLITE_DONE)
            return result;
    }
    SetError("load report");
    return {};
}

bool TimeTrackerStorage::Assign(const std::vector<int>& entry_ids, std::optional<int> project_id)
{
    if(!Execute("BEGIN IMMEDIATE;"))
        return false;
    const Statement statement(m_db, "UPDATE time_table SET project_id=?1 WHERE id=?2 AND (?1 IS NULL OR "
        "EXISTS(SELECT 1 FROM tracker_project p JOIN tracker_company c ON c.id=p.company_id "
        "WHERE p.id=?1 AND NOT p.archived AND NOT c.archived));");
    bool ok = static_cast<bool>(statement);
    for(int id : entry_ids)
    {
        if(!ok || !statement.Bind(1, project_id) || !statement.Bind(2, id) ||
           statement.Step() != SQLITE_DONE || sqlite3_changes(m_db) != 1)
        {
            ok = false;
            break;
        }
        sqlite3_reset(statement.Get());
    }
    if(!ok)
        SetError("assign project");
    return FinishTransaction(ok);
}

bool TimeTrackerStorage::Issue(const time_tracker_billing::Invoice& invoice)
{
    if(!Execute("BEGIN IMMEDIATE;"))
        return false;

    const auto companies = Companies();
    const auto supplier = BillingSupplier();
    if(!companies || !supplier || *supplier != invoice.supplier ||
       std::ranges::find(*companies, invoice.company) == companies->end() || invoice.entries.empty())
    {
        m_lastError = "Billing details changed. Reopen the invoice draft.";
        return FinishTransaction(false);
    }

    const auto [first, last] = std::ranges::minmax_element(invoice.entries, {}, &ReportEntry::start);
    const auto current = Report({first->start, last->start, invoice.company.id, {}, true});
    if(!current)
        return FinishTransaction(false);
    for(const auto& entry : invoice.entries)
    {
        if(std::ranges::find(*current, entry) == current->end())
        {
            m_lastError = "The selected time entries changed. Reopen the invoice draft.";
            return FinishTransaction(false);
        }
    }
    const auto snapshot = time_tracker_billing::MakeInvoice(invoice.company, invoice.supplier, invoice.details,
        invoice.entries);
    if(!snapshot)
    {
        m_lastError = "The selected entries or billing details cannot form a valid invoice.";
        return FinishTransaction(false);
    }

    const auto& details = invoice.details;
    const Statement insert(m_db, "INSERT INTO tracker_invoice(company_id,number,company,invoice_date,"
        "supply_date,due_date,html) VALUES(?,?,?,?,?,?,?);");
    if(!insert || !insert.Bind(1, invoice.company.id) || !insert.Bind(2, details.number) ||
       !insert.Bind(3, invoice.company.name) || !insert.Bind(4, details.invoice_date) ||
       !insert.Bind(5, details.supply_date) || !insert.Bind(6, details.due_date) ||
       !insert.Bind(7, time_tracker_billing::RenderInvoice(*snapshot)) || insert.Step() != SQLITE_DONE)
    {
        if(sqlite3_extended_errcode(m_db) == SQLITE_CONSTRAINT_UNIQUE)
            m_lastError = "This invoice number is already in use.";
        else
            SetError("issue invoice");
        return FinishTransaction(false);
    }
    const auto invoice_id = static_cast<std::int64_t>(sqlite3_last_insert_rowid(m_db));
    const Statement link(m_db, "INSERT INTO tracker_invoice_entry(entry_id,invoice_id) VALUES(?,?);");
    bool ok = static_cast<bool>(link);
    for(const auto& entry : invoice.entries)
    {
        if(!ok || !link.Bind(1, entry.id) || !link.Bind(2, invoice_id) || link.Step() != SQLITE_DONE)
        {
            ok = false;
            break;
        }
        sqlite3_reset(link.Get());
    }
    if(!ok)
        SetError("issue invoice");
    return FinishTransaction(ok);
}

std::optional<std::vector<TimeTrackerStorage::IssuedInvoice>> TimeTrackerStorage::Invoices()
{
    const Statement statement(m_db, "SELECT id,company_id,number,company,invoice_date,supply_date,due_date,html "
        "FROM tracker_invoice ORDER BY invoice_date DESC,id DESC;");
    if(statement)
    {
        std::vector<IssuedInvoice> result;
        int status;
        while((status = statement.Step()) == SQLITE_ROW)
            result.push_back({statement.Int(0), statement.Int(1), statement.Text(2), statement.Text(3),
                statement.Text(4), statement.Text(5), statement.Text(6), statement.Text(7)});
        if(status == SQLITE_DONE)
            return result;
    }
    SetError("load invoices");
    return {};
}

bool TimeTrackerStorage::FinishTransaction(bool success)
{
    if(success && Execute("COMMIT;"))
        return true;
    (void)Execute("ROLLBACK;");
    return false;
}

bool TimeTrackerStorage::Execute(const char* sql)
{
    if(!m_db)
        return false;
    if(sqlite3_exec(m_db, sql, nullptr, nullptr, nullptr) == SQLITE_OK)
        return true;
    SetError("execute");
    return false;
}

void TimeTrackerStorage::SetError(const char* operation)
{
    m_lastError = operation;
    m_lastError += ": ";
    m_lastError += m_db ? sqlite3_errmsg(m_db) : "database is not open";
}
