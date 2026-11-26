#include "TestFramework.hpp"

#include "TimeTrackerStorage.hpp"
#include "TimeTrackerLogic.hpp"

#include <sqlite3.h>

#include <cstdint>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
constexpr std::int64_t March31_2024_0030Utc = 1711845000;
}

TEST_CASE(TimeTrackerCommentsRoundTripThroughPreparedStatements)
{
    TimeTrackerStorage storage(":memory:");
    const std::string comment = "O'Brien — Prüfung 🚗'); DROP TABLE time_table; --";

    const auto id = storage.Insert(100, 200, comment);
    EXPECT_TRUE(id.has_value());

    const auto rows = storage.LoadRange(0, 1000);
    EXPECT_EQ(rows.size(), size_t{1});
    EXPECT_EQ(rows[0].comment, comment);

    EXPECT_TRUE(storage.Insert(300, 400, "still present").has_value());
    EXPECT_EQ(storage.LoadRange(0, 1000).size(), size_t{2});
}

TEST_CASE(TimeTrackerInsertEditDeleteAndReload)
{
    TimeTrackerStorage storage(":memory:");
    const auto id = storage.Insert(1000, 1600, "initial");
    EXPECT_TRUE(id.has_value());
    EXPECT_TRUE(storage.Update(*id, 1100, 1800, "edited ü"));

    auto rows = storage.LoadRange(0, 2000);
    EXPECT_EQ(rows.size(), size_t{1});
    EXPECT_EQ(rows[0].start, std::int64_t{1100});
    EXPECT_EQ(rows[0].end, std::int64_t{1800});
    EXPECT_EQ(rows[0].comment, std::string("edited ü"));

    EXPECT_TRUE(storage.Remove(*id));
    EXPECT_TRUE(storage.LoadRange(0, 2000).empty());
    EXPECT_FALSE(storage.Remove(*id));
}

TEST_CASE(TimeTrackerStoresOverlapsWithoutLosingEitherEntry)
{
    TimeTrackerStorage storage(":memory:");
    EXPECT_TRUE(storage.Insert(100, 300, "first").has_value());
    EXPECT_TRUE(storage.Insert(200, 400, "overlap").has_value());

    const auto rows = storage.LoadRange(0, 500);
    EXPECT_EQ(rows.size(), size_t{2});
    EXPECT_EQ(rows[0].comment, std::string("first"));
    EXPECT_EQ(rows[1].comment, std::string("overlap"));
}

TEST_CASE(TimeTrackerDetectsOverlapsAcrossMidnight)
{
    const std::vector<time_tracker_logic::Interval> intervals{
        {23 * 3600, 25 * 3600},       // 23:00 -> 01:00 next day
        {24 * 3600 + 30 * 60, 26 * 3600},
        {26 * 3600, 27 * 3600}        // touches, but does not overlap
    };
    const auto overlap = time_tracker_logic::DetectOverlaps(intervals);
    EXPECT_TRUE(overlap[0]);
    EXPECT_TRUE(overlap[1]);
    EXPECT_FALSE(overlap[2]);
}

TEST_CASE(TimeTrackerOverlapDetectionHandlesNestedAndInvalidEntries)
{
    const std::vector<time_tracker_logic::Interval> intervals{
        {100, 500}, {200, 300}, {400, 600}, {700, 600}, {800, 800}
    };
    const auto overlap = time_tracker_logic::DetectOverlaps(intervals);
    EXPECT_TRUE(overlap[0]);
    EXPECT_TRUE(overlap[1]);
    EXPECT_TRUE(overlap[2]);
    EXPECT_FALSE(overlap[3]);
    EXPECT_FALSE(overlap[4]);
}

TEST_CASE(TimeTrackerMinutePersistenceGateOnlyFiresOncePerMinute)
{
    EXPECT_FALSE(time_tracker_logic::ShouldPersistElapsedMinute(0, 0));
    EXPECT_FALSE(time_tracker_logic::ShouldPersistElapsedMinute(59, 0));
    EXPECT_TRUE(time_tracker_logic::ShouldPersistElapsedMinute(60, 0));
    EXPECT_FALSE(time_tracker_logic::ShouldPersistElapsedMinute(61, 1));
    EXPECT_FALSE(time_tracker_logic::ShouldPersistElapsedMinute(119, 1));
    EXPECT_TRUE(time_tracker_logic::ShouldPersistElapsedMinute(120, 1));
    EXPECT_FALSE(time_tracker_logic::ShouldPersistElapsedMinute(-1, 0));
}

TEST_CASE(TimeTrackerHandlesMidnightMonthLeapYearAndDstInstants)
{
    TimeTrackerStorage storage(":memory:");
    // 2024-02-29 23:30 -> 2024-03-01 00:30 UTC (leap day/month boundary).
    EXPECT_TRUE(storage.Insert(1709249400, 1709253000, "leap midnight").has_value());
    // Europe/Berlin's 2024 spring-forward instant, stored as UTC epoch seconds.
    EXPECT_TRUE(storage.Insert(March31_2024_0030Utc, March31_2024_0030Utc + 7200, "DST transition").has_value());

    const auto leap = storage.LoadRange(1709240000, 1709250000);
    EXPECT_EQ(leap.size(), size_t{1});
    EXPECT_EQ(leap[0].end - leap[0].start, std::int64_t{3600});

    const auto dst = storage.LoadRange(March31_2024_0030Utc, March31_2024_0030Utc);
    EXPECT_EQ(dst.size(), size_t{1});
    EXPECT_EQ(dst[0].end - dst[0].start, std::int64_t{7200});
}

#if defined(__cpp_lib_chrono) && __cpp_lib_chrono >= 201907L
TEST_CASE(TimeTrackerDstTransitionUsesElapsedTimeRatherThanWallClockDifference)
{
    using namespace std::chrono;
    const auto* berlin = locate_zone("Europe/Berlin");
    const local_seconds before = local_days{2024y / March / 31} + 1h + 30min;
    const local_seconds after = local_days{2024y / March / 31} + 3h + 30min;

    EXPECT_EQ(berlin->to_sys(after) - berlin->to_sys(before), 1h);
    const local_seconds nonexistent = local_days{2024y / March / 31} + 2h + 30min;
    EXPECT_THROW((void)berlin->to_sys(nonexistent), nonexistent_local_time);
}
#endif

TEST_CASE(TimeTrackerFailedTransactionRollsBackAllRows)
{
    TimeTrackerStorage storage(":memory:");
    EXPECT_TRUE(storage.Insert(10, 20, "original").has_value());

    const std::vector<StoredTimeEntry> replacement{
        {100, 30, 40, "valid"},
        {100, 80, 90, "duplicate primary key"}
    };
    EXPECT_FALSE(storage.ReplaceAll(replacement));

    const auto rows = storage.LoadRange(0, 1000);
    EXPECT_EQ(rows.size(), size_t{1});
    EXPECT_EQ(rows[0].comment, std::string("original"));
}
TEST_CASE(TimeTrackerContinuationNameAppendsTheSuffix)
{
    /* The name a session carries after the midnight rollover splits it. The
       rule lived inline in the rollover branch of the panel's minute tick. */
    EXPECT_TRUE(time_tracker_logic::ContinuationName("support") == "support #2");
    EXPECT_TRUE(time_tracker_logic::ContinuationName("") == " #2");
}

TEST_CASE(TimeTrackerTotalWorkLabelKeepsFractionalHours)
{
    /* Two independent computations of this label existed: one truncated to
       whole hours, so 59 minutes of work paid nothing until the next full
       hour; the other kept fractions. Fractions won. */
    EXPECT_TRUE(time_tracker_logic::FormatTotalWorkLabel(3600, 10) == "1.00 / 10.00");
    EXPECT_TRUE(time_tracker_logic::FormatTotalWorkLabel(5400, 10) == "1.50 / 15.00");
    EXPECT_TRUE(time_tracker_logic::FormatTotalWorkLabel(59 * 60, 10) == "0.98 / 9.83");

    /* Negative time reads as zero, which the truncating copy clamped too. */
    EXPECT_TRUE(time_tracker_logic::FormatTotalWorkLabel(-3600, 10) == "0.00 / 0.00");
    EXPECT_TRUE(time_tracker_logic::FormatTotalWorkLabel(0, 10) == "0.00 / 0.00");
}

TEST_CASE(TimeTrackerProjectsFilterLegacyEntriesAndPreserveArchivedHistory)
{
    TimeTrackerStorage storage(":memory:");
    const auto unassigned = storage.Insert(10, 100, "Pre-existing entry");
    ASSERT_TRUE(unassigned);
    ASSERT_TRUE(storage.SaveCompany({.name = "North", .rate_cents = 2900}));
    ASSERT_TRUE(storage.SaveCompany({.name = "South", .rate_cents = 3200}));
    const auto companies = storage.Companies();
    ASSERT_TRUE(companies);
    ASSERT_EQ(companies->size(), size_t{2});
    const auto& north = companies->front();
    const auto& south = companies->back();
    ASSERT_TRUE(storage.SaveProject({.company_id = north.id, .name = "Custom", .rate_cents = 3150}));
    const auto projects = storage.Projects();
    ASSERT_TRUE(projects);
    ASSERT_EQ(projects->size(), size_t{3});
    const auto& custom = projects->front();
    const auto& north_general = (*projects)[1];
    const auto& south_general = projects->back();
    EXPECT_EQ(north_general.company_id, north.id);
    EXPECT_EQ(south_general.company_id, south.id);

    auto report = storage.Report({0, 1000, 0, {}, false});
    ASSERT_TRUE(report && report->size() == 1);
    EXPECT_EQ(report->front().id, *unassigned);
    ASSERT_TRUE(storage.Assign({*unassigned}, north_general.id));
    ASSERT_TRUE(storage.Insert(110, 210, "North project", custom.id));
    ASSERT_TRUE(storage.Insert(200, 300, "South project", south_general.id));
    report = storage.Report({0, 1000, north.id, {}, false});
    ASSERT_TRUE(report && report->size() == 2);
    EXPECT_EQ(report->front().rate_cents, 2900);
    EXPECT_EQ(report->back().rate_cents, 3150);
    EXPECT_TRUE(report->back().overlap);
    EXPECT_EQ(report->back().BillableSeconds(), std::int64_t{0});

    auto archived = north;
    archived.archived = true;
    ASSERT_TRUE(storage.SaveCompany(archived));
    EXPECT_FALSE(storage.Assign({*unassigned}, custom.id));
    report = storage.Report({0, 1000, north.id, north_general.id, false});
    ASSERT_TRUE(report && report->size() == 1);
    EXPECT_EQ(report->front().id, *unassigned);
    EXPECT_EQ(report->front().BillableSeconds(), std::int64_t{90});
}

TEST_CASE(TimeTrackerMigratesAnExistingFourColumnDatabase)
{
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    struct TemporaryDatabase
    {
        std::filesystem::path path;
        ~TemporaryDatabase() { std::error_code error; std::filesystem::remove(path, error); }
    } file{"time-tracker-legacy-" + std::to_string(nonce) + ".db"};

    sqlite3* legacy{};
    const int opened = sqlite3_open(file.path.string().c_str(), &legacy);
    const int created = opened == SQLITE_OK ? sqlite3_exec(legacy,
        "CREATE TABLE time_table(id INTEGER PRIMARY KEY,start INTEGER NOT NULL,end INTEGER NOT NULL,comment TEXT NOT NULL);"
        "INSERT INTO time_table VALUES(42,100,200,'Legacy note');", nullptr, nullptr, nullptr) : opened;
    sqlite3_close(legacy);
    ASSERT_EQ(created, SQLITE_OK);

    {
        TimeTrackerStorage first_open(file.path);
        ASSERT_TRUE(first_open.IsOpen());
        ASSERT_TRUE(first_open.SaveCompany({.name = "Client"}));
        const auto rows = first_open.Report({0, 300, 0, {}, false});
        ASSERT_TRUE(rows && rows->size() == 1);
        EXPECT_EQ(rows->front().id, 42);
        EXPECT_EQ(rows->front().comment, std::string("Legacy note"));
        const auto projects = first_open.Projects();
        ASSERT_TRUE(projects && projects->size() == 1);
        EXPECT_TRUE(first_open.Assign({42}, projects->front().id));
    }
    TimeTrackerStorage reopened(file.path);
    ASSERT_TRUE(reopened.IsOpen());
    const auto rows = reopened.LoadRange(0, 300);
    ASSERT_EQ(rows.size(), size_t{1});
    EXPECT_TRUE(rows.front().project_id);
}

TEST_CASE(TimeTrackerIssuedInvoicesSnapshotValuesAndLockEntriesAtomically)
{
    namespace billing = time_tracker_billing;
    TimeTrackerStorage storage(":memory:");
    ASSERT_TRUE(storage.SaveCompany({.name = "Example & Co", .rate_cents = 2900}));
    ASSERT_TRUE(storage.SaveSupplier({.name = "Supplier", .bank = "Example Bank", .iban = "TEST-IBAN"}));
    const auto companies = storage.Companies();
    const auto projects = storage.Projects();
    const auto supplier = storage.BillingSupplier();
    ASSERT_TRUE(companies && companies->size() == 1 && projects && projects->size() == 1 && supplier);
    auto company = companies->front();
    const int project_id = projects->front().id;
    const auto id = storage.Insert(0, 534096, "148.36 hours", project_id);
    const auto next_id = storage.Insert(540000, 543600, "following period", project_id);
    ASSERT_TRUE(id && next_id);
    const auto report = storage.Report({0, 0, company.id, project_id, true});
    ASSERT_TRUE(report && report->size() == 1);
    const billing::InvoiceDetails details{"102026", "2026-10-31", "2026-10-31", "2026-11-15"};
    const auto invoice = billing::MakeInvoice(company, *supplier, details, *report);
    ASSERT_TRUE(invoice);
    EXPECT_EQ(invoice->subtotal_cents, std::int64_t{430244});
    ASSERT_TRUE(storage.Issue(*invoice));
    EXPECT_FALSE(storage.Issue(*invoice));
    EXPECT_FALSE(storage.Update(*id, 0, 1000, "edit"));
    EXPECT_FALSE(storage.Remove(*id));
    EXPECT_FALSE(storage.Assign({*next_id, *id}, std::nullopt));
    const auto uninvoiced = storage.Report({0, 600000, company.id, {}, true});
    ASSERT_TRUE(uninvoiced && uninvoiced->size() == 1);
    EXPECT_EQ(uninvoiced->front().id, *next_id);
    const auto duplicate = billing::MakeInvoice(company, *supplier, details, *uninvoiced);
    ASSERT_TRUE(duplicate);
    EXPECT_FALSE(storage.Issue(*duplicate));
    EXPECT_TRUE(storage.Update(*next_id, 540000, 543600, "still editable"));

    company.name = "Renamed";
    company.rate_cents = 4500;
    EXPECT_TRUE(storage.SaveCompany(company));
    const auto issued = storage.Invoices();
    ASSERT_TRUE(issued && issued->size() == 1);
    const auto& html = issued->front().html;
    EXPECT_TRUE(html.find("Example &amp; Co") != std::string::npos);
    EXPECT_TRUE(html.find("4302,44") != std::string::npos);
    EXPECT_TRUE(html.find("148,36") != std::string::npos);
    EXPECT_TRUE(html.find("Renamed") == std::string::npos);
}

