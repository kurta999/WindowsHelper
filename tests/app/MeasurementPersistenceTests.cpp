// Tests for the measurement database, against a real SQLite file.
//
// This is the one layer the end-to-end suite stands in for, because a
// networking test has no business opening a database. It is exercised here
// instead, the same way TimeTrackerStorageTests exercises the time tracker's
// storage: a real Sqlite3Database on a scratch file, no fakes below the
// IDatabase seam.
//
// The values go into the table scaled by ten and come back out divided by ten,
// which is exactly the kind of asymmetry that survives a code review and not a
// round trip.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace std::chrono_literals;

// !\brief A scratch database file that removes itself.
//
// MeasurementRepository and GraphGenerator keep the `const char*` they are
// given rather than a copy of it, so the name has to outlive them.
class ScopedDatabaseFile
{
public:
    ScopedDatabaseFile() :
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-meas-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db")),
        m_name(m_path.generic_string())
    {
    }

    ~ScopedDatabaseFile()
    {
        std::error_code ec;
        std::filesystem::remove(m_path, ec);
    }

    [[nodiscard]] const char* Name() const { return m_name.c_str(); }

private:
    std::filesystem::path m_path;
    std::string m_name;
};

[[nodiscard]] Measurement MakeMeasurement(float temp, int co2)
{
    return Measurement(temp, 45.5f, co2, 12.5f, 3, 7, 11, 1013.7f,
        10.1f, 20.2f, 30.3f, 250, 4000, 1, "12:00:00");
}

class MeasurementPersistenceTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        repository = std::make_unique<MeasurementRepository>(file.Name(), database);
        generator = std::make_unique<GraphGenerator>(file.Name(), database);
        generator->SetGraphHours(0, 24);
        generator->SetGraphHours(1, 24 * 7);
    }

    void TearDown() override
    {
        generator.reset();
        repository.reset();
    }

    // !\brief Runs one generation pass and hands back what it produced.
    [[nodiscard]] std::optional<GraphData> Generate(std::uint16_t resolution = 150)
    {
        generator->Generate(resolution);
        generator->WaitIfRunning();
        return generator->TakeCompleted();
    }

    // !\brief Reads rows straight out of the file, bypassing the generator.
    [[nodiscard]] std::vector<std::vector<std::string>> Query(const std::string& sql)
    {
        std::vector<std::vector<std::string>> rows;
        DBStream stream(file.Name(), database);
        if(!stream)
            return rows;

        stream.SendQueryAndFetch(sql, [&rows](std::unique_ptr<Result>& result)
        {
            while(result->StepNext())
            {
                std::vector<std::string> row;
                for(int column = 0; column < result->GetColumnCount(); ++column)
                    row.emplace_back(result->GetColumnText(column));
                rows.push_back(std::move(row));
            }
        });
        return rows;
    }

    ScopedDatabaseFile file;
    Sqlite3Database database;
    std::unique_ptr<MeasurementRepository> repository;
    std::unique_ptr<GraphGenerator> generator;
};
}

/* --- Writing --- */

TEST_F(MeasurementPersistenceTest, TheFirstInsertCreatesTheTable)
{
    repository->Insert(MakeMeasurement(21.0f, 500));

    const auto tables = Query("SELECT name FROM sqlite_master WHERE type='table' AND name='data'");
    ASSERT_EQ(tables.size(), 1u) << "the measurement table was not created";
}

TEST_F(MeasurementPersistenceTest, FloatFieldsAreStoredScaledByTenAndIntegersAsThemselves)
{
    repository->Insert(MakeMeasurement(21.34f, 512));

    const auto rows = Query("SELECT temp, hum, co2, voc, co, pm25, pm10, pressure, r, g, b, lux, cct, uv FROM data");
    ASSERT_EQ(rows.size(), 1u);

    EXPECT_EQ(rows[0][0], "213") << "21.34 rounds to 213 tenths";
    EXPECT_EQ(rows[0][1], "455");
    EXPECT_EQ(rows[0][2], "512") << "CO2 is a whole number, not a tenth";
    EXPECT_EQ(rows[0][3], "125");
    EXPECT_EQ(rows[0][4], "3");
    EXPECT_EQ(rows[0][5], "7");
    EXPECT_EQ(rows[0][6], "11");
    EXPECT_EQ(rows[0][7], "10137");
    EXPECT_EQ(rows[0][8], "101");
    EXPECT_EQ(rows[0][9], "202");
    EXPECT_EQ(rows[0][10], "303");
    EXPECT_EQ(rows[0][11], "250");
    EXPECT_EQ(rows[0][12], "4000");
    EXPECT_EQ(rows[0][13], "1");
}

TEST_F(MeasurementPersistenceTest, EveryInsertAppendsARowAndStampsItWithTheCurrentTime)
{
    const auto before = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    repository->Insert(MakeMeasurement(20.0f, 400));
    repository->Insert(MakeMeasurement(22.0f, 500));
    repository->Insert(MakeMeasurement(24.0f, 600));

    const auto rows = Query("SELECT temp, time FROM data ORDER BY rowid ASC");
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0][0], "200");
    EXPECT_EQ(rows[2][0], "240");

    const auto stamped = std::stoll(rows[0][1]);
    EXPECT_GE(stamped, before - 86400) << "the timestamp is not a plausible unix time";
    EXPECT_LE(stamped, before + 86400);
}

/* --- Reading back --- */

TEST_F(MeasurementPersistenceTest, TheLatestQueryReturnsWhatWasWrittenUndoingTheScaling)
{
    repository->Insert(MakeMeasurement(21.3f, 512));

    const auto generated = Generate();
    ASSERT_TRUE(generated.has_value()) << "the generator produced nothing";
    ASSERT_EQ(generated->latest.size(), 1u);

    const Measurement& read = *generated->latest.front();
    EXPECT_FLOAT_EQ(read.temp, 21.3f);
    EXPECT_FLOAT_EQ(read.hum, 45.5f);
    EXPECT_EQ(read.co2, 512);
    EXPECT_FLOAT_EQ(read.voc, 12.5f);
    EXPECT_EQ(read.co, 3);
    EXPECT_EQ(read.pm25, 7);
    EXPECT_EQ(read.pm10, 11);
    EXPECT_FLOAT_EQ(read.pressure, 1013.7f);
    EXPECT_EQ(read.lux, 250);
    EXPECT_EQ(read.cct, 4000);
    EXPECT_EQ(read.uv, 1);
    EXPECT_FALSE(read.time.empty()) << "the row's timestamp should be rendered as a time of day";
}

TEST_F(MeasurementPersistenceTest, TheLatestQueryIsCappedByTheResolutionAndOrderedOldestFirst)
{
    for(int index = 0; index < 10; ++index)
        repository->Insert(MakeMeasurement(20.0f + static_cast<float>(index), 400));

    const auto generated = Generate(4);
    ASSERT_TRUE(generated.has_value());
    ASSERT_EQ(generated->latest.size(), 4u) << "the resolution is what bounds the latest window";

    // The four newest rows, oldest of them first, so a chart draws left to right.
    EXPECT_FLOAT_EQ(generated->latest[0]->temp, 26.0f);
    EXPECT_FLOAT_EQ(generated->latest[3]->temp, 29.0f);
}

TEST_F(MeasurementPersistenceTest, TheDayAndWeekSeriesCarryTheAverageMaximumAndMinimum)
{
    repository->Insert(MakeMeasurement(20.0f, 400));
    repository->Insert(MakeMeasurement(30.0f, 600));

    const auto generated = Generate(1);  /* one bucket, so the aggregate is over everything */
    ASSERT_TRUE(generated.has_value());

    ASSERT_EQ(generated->day[0].size(), 1u);
    EXPECT_FLOAT_EQ(generated->day[0][0]->temp, 25.0f) << "slot 0 is the average";
    ASSERT_EQ(generated->day[1].size(), 1u);
    EXPECT_FLOAT_EQ(generated->day[1][0]->temp, 30.0f) << "slot 1 is the maximum";
    ASSERT_EQ(generated->day[2].size(), 1u);
    EXPECT_FLOAT_EQ(generated->day[2][0]->temp, 20.0f) << "slot 2 is the minimum";

    ASSERT_EQ(generated->week[0].size(), 1u);
    EXPECT_FLOAT_EQ(generated->week[0][0]->temp, 25.0f);
}

TEST_F(MeasurementPersistenceTest, RowsOlderThanTheConfiguredWindowAreLeftOut)
{
    repository->Insert(MakeMeasurement(20.0f, 400));

    // Push the only row two days into the past. The day window is 24 hours, the
    // week window is 168, so it should fall out of one and stay in the other.
    {
        DBStream stream(file.Name(), database);
        ASSERT_TRUE(static_cast<bool>(stream));
        stream.ExecuteQuery("UPDATE data SET time = time - (2 * 24 * 3600)");
    }

    const auto generated = Generate(1);
    ASSERT_TRUE(generated.has_value());

    EXPECT_TRUE(generated->day[0].empty()) << "a two day old row is not part of the last day";
    EXPECT_EQ(generated->week[0].size(), 1u) << "but it is part of the last week";
    EXPECT_EQ(generated->latest.size(), 1u) << "the latest window has no time limit";
}

TEST_F(MeasurementPersistenceTest, AnEmptyDatabaseProducesEmptySeriesRatherThanFailing)
{
    const auto generated = Generate();

    ASSERT_TRUE(generated.has_value()) << "a generation pass over nothing still has to complete";
    EXPECT_TRUE(generated->latest.empty());
    for(int slot = 0; slot < 3; ++slot)
    {
        EXPECT_TRUE(generated->day[slot].empty());
        EXPECT_TRUE(generated->week[slot].empty());
    }
}

/* --- The generator's own state --- */

TEST_F(MeasurementPersistenceTest, GeneratedDataIsHandedOverExactlyOnce)
{
    repository->Insert(MakeMeasurement(21.0f, 500));

    generator->Generate(150);
    generator->WaitIfRunning();

    EXPECT_TRUE(generator->TakeCompleted().has_value());
    EXPECT_FALSE(generator->TakeCompleted().has_value())
        << "taking the result twice would hand the GUI the same rows again";
}

TEST_F(MeasurementPersistenceTest, NothingIsWaitingBeforeTheFirstGeneration)
{
    EXPECT_FALSE(generator->TakeCompleted().has_value());
}

TEST_F(MeasurementPersistenceTest, TheGraphWindowsAreKeptPerSlot)
{
    generator->SetGraphHours(0, 12);
    generator->SetGraphHours(1, 240);

    EXPECT_EQ(generator->GetGraphHours(0), 12u);
    EXPECT_EQ(generator->GetGraphHours(1), 240u);

    generator->SetGraphHours(0, 48);
    EXPECT_EQ(generator->GetGraphHours(0), 48u);
    EXPECT_EQ(generator->GetGraphHours(1), 240u) << "the two slots must not share a value";
}

TEST_F(MeasurementPersistenceTest, TheLastUpdateTimeMovesForwardWithEachGeneration)
{
    repository->Insert(MakeMeasurement(21.0f, 500));

    const auto before = generator->GetLastUpdateTime();
    std::this_thread::sleep_for(5ms);
    generator->Generate(150);
    generator->WaitIfRunning();

    EXPECT_GT(generator->GetLastUpdateTime(), before);
}

TEST_F(MeasurementPersistenceTest, ShutdownIsSafeWhileAGenerationIsInFlight)
{
    for(int index = 0; index < 200; ++index)
        repository->Insert(MakeMeasurement(20.0f + static_cast<float>(index % 10), 400 + index));

    generator->Generate(150);
    generator->Shutdown();  /* must join rather than leave the query running */

    SUCCEED() << "the generator shut down without leaving its worker behind";
}

TEST_F(MeasurementPersistenceTest, AGenerationOverAPathThatCannotBeOpenedFailsQuietly)
{
    GraphGenerator broken("/this/directory/does/not/exist/measurements.db", database);
    broken.Generate(150);
    broken.WaitIfRunning();

    EXPECT_FALSE(broken.TakeCompleted().has_value())
        << "a database that cannot be opened must not produce a result";
}

TEST_F(MeasurementPersistenceTest, AnInsertIntoAPathThatCannotBeOpenedIsANoOp)
{
    MeasurementRepository broken("/this/directory/does/not/exist/measurements.db", database);
    broken.Insert(MakeMeasurement(21.0f, 500));

    SUCCEED() << "an unwritable database must not take the caller down with it";
}

/* --- The coordinator --- */

TEST(MeasurementDatabaseLogicTest, TheCoordinatorPassesTheGraphWindowsThroughToTheGenerator)
{
    DatabaseLogic logic;

    logic.SetGraphHours(0, 24);
    logic.SetGraphHours(1, 168);

    EXPECT_EQ(logic.GetGraphHours(0), 24u);
    EXPECT_EQ(logic.GetGraphHours(1), 168u);
    EXPECT_FALSE(logic.TakeGeneratedGraphs().has_value());
}
