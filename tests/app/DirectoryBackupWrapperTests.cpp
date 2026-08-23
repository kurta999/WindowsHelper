// Tests for the DirectoryBackup wrapper.
//
// backup_core - the copying, the ignore rules, the rotation arithmetic - is
// already covered by the dependency-free suite. What was not covered is the
// class around it: the entry registry the settings file fills, the string
// parsing that turns one settings line into an entry, and the async backup that
// actually puts files on disk and reports a summary.
//
// Every backup here runs against scratch directories.

#include <gtest/gtest.h>

#include "BackupSettings.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace std::chrono_literals;

// !\brief A scratch tree that removes itself.
class ScopedTempDirectory
{
public:
    ScopedTempDirectory() :
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-backup-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    [[nodiscard]] std::filesystem::path Sub(const std::string& name) const
    {
        const auto path = m_path / name;
        std::filesystem::create_directories(path);
        return path;
    }

    [[nodiscard]] std::filesystem::path Path(const std::string& name) const { return m_path / name; }

private:
    std::filesystem::path m_path;
};

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << content;
}

[[nodiscard]] std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// !\brief Records the backup notifications the application would raise.
class RecordingBackupSink final : public IBackupEventSink
{
public:
    void OnBackupStarted() override
    {
        std::scoped_lock lock(m_mutex);
        ++started;
    }

    void OnBackupFinished(const BackupSummary& summary) override
    {
        std::scoped_lock lock(m_mutex);
        ++finished;
        last = summary;
    }

    [[nodiscard]] int Started() const { std::scoped_lock lock(m_mutex); return started; }
    [[nodiscard]] int Finished() const { std::scoped_lock lock(m_mutex); return finished; }
    [[nodiscard]] BackupSummary Last() const { std::scoped_lock lock(m_mutex); return last; }

private:
    mutable std::mutex m_mutex;
    int started = 0;
    int finished = 0;
    BackupSummary last;
};

// !\brief The directories a backup entry a test builds refers to.
[[nodiscard]] BackupEntry MakeEntry(std::filesystem::path from,
    std::vector<std::filesystem::path> to, std::vector<std::string> ignore = {},
    int max_backups = 0, bool calculate_hash = false)
{
    return BackupEntry(std::move(from), std::move(to), std::move(ignore), max_backups,
        /*compress=*/false, calculate_hash, /*hash_buf_size=*/1);
}

// !\brief The single directory a finished backup produced under `destination`.
[[nodiscard]] std::vector<std::filesystem::path> BackupsIn(const std::filesystem::path& destination)
{
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for(const auto& entry : std::filesystem::directory_iterator(destination, ec))
        if(entry.is_directory())
            found.push_back(entry.path());
    return found;
}

class DirectoryBackupTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        /* One instance per case, now that this is not a singleton. The
           destroy-and-recreate dance existed only to undo the last case. */
        owned = std::make_unique<DirectoryBackup>();
        backup = owned.get();
        backup->SetEventSink(&sink);
        backup->SetBackupTimeFormat("_%Y_%m_%d %H_%M_%S");
    }

    void TearDown() override
    {
        if(backup)
            backup->SetEventSink(nullptr);
        owned.reset();
        backup = nullptr;
    }

    // !\brief Starts a backup and waits until the sink reports it finished.
    [[nodiscard]] bool RunBackup(int id)
    {
        const int before = sink.Finished();
        backup->BackupFile(id);

        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while(sink.Finished() == before && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(10ms);
        return sink.Finished() > before;
    }

    ScopedTempDirectory temp;
    RecordingBackupSink sink;
    std::unique_ptr<DirectoryBackup> owned;
    DirectoryBackup* backup = nullptr;
};
}

/* --- Describing a backup --- */

TEST_F(DirectoryBackupTest, AnEntryOverAnExistingDirectoryIsValid)
{
    const auto source = temp.Sub("source");
    EXPECT_TRUE(MakeEntry(source, { temp.Sub("destination") }).IsValid(backup->FileSystem()));
}

TEST_F(DirectoryBackupTest, AnEntryOverAMissingPathOrAFileIsNotValid)
{
    EXPECT_FALSE(MakeEntry(temp.Path("does-not-exist"), { temp.Sub("destination") }).IsValid(backup->FileSystem()));

    const auto file = temp.Path("a-file.txt");
    WriteFile(file, "not a directory");
    EXPECT_FALSE(MakeEntry(file, { temp.Sub("destination") }).IsValid(backup->FileSystem()))
        << "a backup source has to be a directory";
}

TEST_F(DirectoryBackupTest, OneSettingsLineBecomesOneEntryWithEveryDestinationAndIgnoreRule)
{
    const auto source = temp.Sub("source");
    const auto first = temp.Sub("first");
    const auto second = temp.Sub("second");

    backup->LoadEntry(source.generic_string(),
        first.generic_string() + "|" + second.generic_string(),
        ".git|build|Debug", 5, false, true, 2);

    const auto entries = backup->GetEntries();
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].from, source);
    ASSERT_EQ(entries[0].to.size(), 2u);
    EXPECT_EQ(entries[0].to[0], first);
    EXPECT_EQ(entries[0].to[1], second);
    ASSERT_EQ(entries[0].ignore_list.size(), 3u);
    EXPECT_EQ(entries[0].ignore_list[0], ".git");
    EXPECT_EQ(entries[0].ignore_list[2], "Debug");
    EXPECT_EQ(entries[0].max_backups, 5);
    EXPECT_TRUE(entries[0].calculate_hash);
    EXPECT_FALSE(entries[0].m_Compress);
    EXPECT_EQ(entries[0].hash_buf_size, 2u);
}

TEST_F(DirectoryBackupTest, RepeatedSeparatorsInASettingsLineDoNotProduceEmptyEntries)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");

    backup->LoadEntry(source.generic_string(), destination.generic_string(), "a||b", 1, false, false, 1);

    const auto entries = backup->GetEntries();
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_EQ(entries[0].ignore_list.size(), 2u) << "the empty piece between the separators is dropped";
    EXPECT_EQ(entries[0].ignore_list[0], "a");
    EXPECT_EQ(entries[0].ignore_list[1], "b");
}

/* --- The settings file <-> entry mapping --- */

namespace
{
// !\brief A [Backup_N] section over real scratch directories.
[[nodiscard]] backup_settings::RawEntry MakeRawEntry(const std::filesystem::path& from,
    const std::filesystem::path& first, const std::filesystem::path& second)
{
    backup_settings::RawEntry raw;
    raw.from = from.generic_string();
    raw.to = first.generic_string() + "|" + second.generic_string();
    raw.ignore = ".git|build|Debug";
    raw.max_backups = "5";
    raw.compress = "0";
    raw.calculate_hash = "1";
    raw.buffer_size = "16";
    return raw;
}
}

TEST_F(DirectoryBackupTest, EverySettingsFieldArrivesInTheEntryWithItsOwnType)
{
    const auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    backup_settings::AddEntry(*backup, raw);

    const auto entries = backup->GetEntries();
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].from.generic_string(), raw.from);
    ASSERT_EQ(entries[0].to.size(), 2u);
    ASSERT_EQ(entries[0].ignore_list.size(), 3u);
    EXPECT_EQ(entries[0].max_backups, 5);
    EXPECT_FALSE(entries[0].m_Compress);
    EXPECT_TRUE(entries[0].calculate_hash);
}

TEST_F(DirectoryBackupTest, ABufferSizeIsKeptAsASizeRatherThanCollapsedToATruthValue)
{
    // BufferSize was read through the truth test into a bool, so every non-zero
    // size arrived as 1 MB and the setting did nothing.
    auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    raw.buffer_size = "16";
    backup_settings::AddEntry(*backup, raw);

    ASSERT_EQ(backup->GetEntries().size(), 1u);
    EXPECT_EQ(backup->GetEntries()[0].hash_buf_size, size_t{16});
}

TEST_F(DirectoryBackupTest, AnEntryFormatsBackIntoTheSectionItWasLoadedFrom)
{
    const auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    backup_settings::AddEntry(*backup, raw);

    ASSERT_EQ(backup->GetEntries().size(), 1u);
    const auto written = backup_settings::Format(backup->GetEntries()[0]);

    EXPECT_EQ(written.from, raw.from);
    EXPECT_EQ(written.to, raw.to);
    EXPECT_EQ(written.ignore, raw.ignore);
    EXPECT_EQ(written.max_backups, raw.max_backups);
    EXPECT_EQ(written.compress, raw.compress);
    EXPECT_EQ(written.calculate_hash, raw.calculate_hash);
    EXPECT_EQ(written.buffer_size, raw.buffer_size);
}

TEST_F(DirectoryBackupTest, ASavedEntryLoadsBackAsTheSameEntry)
{
    const auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    backup_settings::AddEntry(*backup, raw);
    const auto first_pass = backup->GetEntries();
    ASSERT_EQ(first_pass.size(), 1u);

    backup->Clear();
    backup_settings::AddEntry(*backup, backup_settings::Format(first_pass[0]));

    const auto second_pass = backup->GetEntries();
    ASSERT_EQ(second_pass.size(), 1u);
    EXPECT_EQ(second_pass[0].from, first_pass[0].from);
    EXPECT_EQ(second_pass[0].to, first_pass[0].to);
    EXPECT_EQ(second_pass[0].ignore_list, first_pass[0].ignore_list);
    EXPECT_EQ(second_pass[0].max_backups, first_pass[0].max_backups);
    EXPECT_EQ(second_pass[0].m_Compress, first_pass[0].m_Compress);
    EXPECT_EQ(second_pass[0].calculate_hash, first_pass[0].calculate_hash);
    EXPECT_EQ(second_pass[0].hash_buf_size, first_pass[0].hash_buf_size);
}

TEST_F(DirectoryBackupTest, ANumericBackupSettingThatIsNotANumberStopsTheLoad)
{
    auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    raw.buffer_size = "plenty";
    EXPECT_THROW(backup_settings::AddEntry(*backup, raw), std::runtime_error)
        << "a size that cannot be read must stop the load, not become a guess";
    EXPECT_TRUE(backup->GetEntries().empty());

    raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    raw.max_backups = "";
    EXPECT_THROW(backup_settings::AddEntry(*backup, raw), std::runtime_error);
}

TEST_F(DirectoryBackupTest, ABackupLimitIsFoldedIntoTheRangeThatMeansSomething)
{
    // At or below zero is the documented "unlimited", stored as zero so the
    // meaning does not depend on which negative number was typed.
    auto raw = MakeRawEntry(temp.Sub("source"), temp.Sub("first"), temp.Sub("second"));
    raw.max_backups = "-4";
    backup_settings::AddEntry(*backup, raw);
    ASSERT_EQ(backup->GetEntries().size(), 1u);
    EXPECT_EQ(backup->GetEntries()[0].max_backups, 0);

    backup->Clear();
    raw.max_backups = "999999999999";  /* would not even fit in an int */
    backup_settings::AddEntry(*backup, raw);
    ASSERT_EQ(backup->GetEntries().size(), 1u);
    EXPECT_EQ(backup->GetEntries()[0].max_backups, BackupEntry::max_backups_limit);

    backup->Clear();
    raw.max_backups = "7";
    backup_settings::AddEntry(*backup, raw);
    EXPECT_EQ(backup->GetEntries()[0].max_backups, 7) << "a sensible limit is left alone";
}

TEST_F(DirectoryBackupTest, IgnoreRulesSurviveNonAsciiCharacters)
{
    // The rules used to be converted to wide strings and back through a path,
    // which did not round-trip for anything outside ASCII.
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "keep.txt", "keep");
    WriteFile(source / "arvizturo" / "note.txt", "drop");

    backup->LoadEntry(source.generic_string(), destination.generic_string(),
        "arvizturo|Debug", 0, false, false, 1);

    const auto entries = backup->GetEntries();
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_EQ(entries[0].ignore_list.size(), 2u);
    EXPECT_EQ(entries[0].ignore_list[0], "arvizturo");

    // And what goes back to the settings file is what came out of it.
    EXPECT_EQ(backup_settings::Format(entries[0]).ignore, "arvizturo|Debug");
}

/* --- The entry registry --- */

TEST_F(DirectoryBackupTest, EntriesAreAddedReadBackAndRemovedByTheirIndex)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");

    const auto first = backup->AddEntry(MakeEntry(source, { destination }));
    const auto second = backup->AddEntry(MakeEntry(source, { destination }, {}, 3));
    EXPECT_EQ(first, 0u);
    EXPECT_EQ(second, 1u);
    EXPECT_EQ(backup->GetEntries().size(), 2u);

    const auto read_back = backup->GetEntry(second);
    ASSERT_TRUE(read_back.has_value());
    EXPECT_EQ(read_back->max_backups, 3);

    EXPECT_TRUE(backup->RemoveEntry(first));
    EXPECT_EQ(backup->GetEntries().size(), 1u);
    EXPECT_EQ(backup->GetEntry(0)->max_backups, 3) << "the remaining entry moved down";
}

TEST_F(DirectoryBackupTest, AnIndexThatDoesNotExistIsRefusedRatherThanCrashing)
{
    EXPECT_FALSE(backup->GetEntry(0).has_value());
    EXPECT_FALSE(backup->RemoveEntry(0));
    EXPECT_FALSE(backup->UpdateEntry(0, MakeEntry(temp.Sub("source"), { temp.Sub("destination") })));

    backup->AddEntry(MakeEntry(temp.Sub("source"), { temp.Sub("destination") }));
    EXPECT_FALSE(backup->GetEntry(1).has_value());
    EXPECT_FALSE(backup->RemoveEntry(7));
}

TEST_F(DirectoryBackupTest, UpdatingAnEntryReplacesItInPlace)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    const auto id = backup->AddEntry(MakeEntry(source, { destination }, {}, 1));

    ASSERT_TRUE(backup->UpdateEntry(id, MakeEntry(source, { destination }, {}, 9)));

    EXPECT_EQ(backup->GetEntries().size(), 1u);
    EXPECT_EQ(backup->GetEntry(id)->max_backups, 9);
}

TEST_F(DirectoryBackupTest, ClearingRemovesEveryEntry)
{
    backup->AddEntry(MakeEntry(temp.Sub("source"), { temp.Sub("destination") }));
    backup->AddEntry(MakeEntry(temp.Sub("source2"), { temp.Sub("destination2") }));

    backup->Clear();

    EXPECT_TRUE(backup->GetEntries().empty());
    EXPECT_FALSE(backup->GetEntry(0).has_value());
}

TEST_F(DirectoryBackupTest, TheBackupTimeFormatIsKeptAsItWasSet)
{
    backup->SetBackupTimeFormat("_%Y%m%d");
    EXPECT_EQ(backup->GetBackupTimeFormat(), "_%Y%m%d");
}

TEST_F(DirectoryBackupTest, NoBackupIsInProgressBeforeOneWasStarted)
{
    EXPECT_FALSE(backup->IsInProgress());
    EXPECT_FALSE(backup->IsCancelled());
    EXPECT_TRUE(backup->GetCurrentFile().empty());
}

/* --- Running a backup --- */

TEST_F(DirectoryBackupTest, ABackupCopiesTheSourceTreeIntoATimestampedDirectory)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "top.txt", "top level");
    WriteFile(source / "nested" / "inner.txt", "nested file");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id))) << "the backup never finished";

    const auto produced = BackupsIn(destination);
    ASSERT_EQ(produced.size(), 1u);
    EXPECT_TRUE(produced[0].filename().string().starts_with("source"))
        << "the backup is named after the source plus a timestamp, got "
        << produced[0].filename().string();

    EXPECT_EQ(ReadFile(produced[0] / "top.txt"), "top level");
    EXPECT_EQ(ReadFile(produced[0] / "nested" / "inner.txt"), "nested file");
}

TEST_F(DirectoryBackupTest, TheEventSinkIsToldWhenABackupStartsAndFinishes)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "one.txt", "12345");
    WriteFile(source / "two.txt", "67890");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_EQ(sink.Started(), 1);
    EXPECT_EQ(sink.Finished(), 1);

    const auto summary = sink.Last();
    EXPECT_TRUE(summary.success);
    EXPECT_EQ(summary.file_count, 2u);
    EXPECT_EQ(summary.bytes_copied, 10u);
    EXPECT_EQ(summary.destination_count, 1u);
    EXPECT_EQ(summary.destination, destination);
    EXPECT_GT(summary.duration_ns, 0);
}

TEST_F(DirectoryBackupTest, EveryDestinationGetsItsOwnCopy)
{
    const auto source = temp.Sub("source");
    const auto first = temp.Sub("first");
    const auto second = temp.Sub("second");
    WriteFile(source / "file.txt", "shared");

    const auto id = backup->AddEntry(MakeEntry(source, { first, second }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    ASSERT_EQ(BackupsIn(first).size(), 1u);
    ASSERT_EQ(BackupsIn(second).size(), 1u);
    EXPECT_EQ(ReadFile(BackupsIn(first)[0] / "file.txt"), "shared");
    EXPECT_EQ(ReadFile(BackupsIn(second)[0] / "file.txt"), "shared");
    EXPECT_EQ(sink.Last().destination_count, 2u);
}

TEST_F(DirectoryBackupTest, IgnoredPathsAreLeftOutOfTheCopy)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "kept.txt", "kept");
    WriteFile(source / ".git" / "config", "not wanted");
    WriteFile(source / "build" / "output.o", "not wanted either");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }, { ".git", "build" }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    const auto produced = BackupsIn(destination);
    ASSERT_EQ(produced.size(), 1u);
    EXPECT_TRUE(std::filesystem::exists(produced[0] / "kept.txt"));
    EXPECT_FALSE(std::filesystem::exists(produced[0] / ".git"))
        << "an ignored directory must not be copied";
    EXPECT_FALSE(std::filesystem::exists(produced[0] / "build"));

    EXPECT_EQ(sink.Last().file_count, 1u) << "ignored files must not be counted either";
}

TEST_F(DirectoryBackupTest, ADestinationDirectoryThatDoesNotExistYetIsCreated)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Path("not-created-yet");
    WriteFile(source / "file.txt", "content");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    ASSERT_TRUE(std::filesystem::exists(destination));
    ASSERT_EQ(BackupsIn(destination).size(), 1u);
}

TEST_F(DirectoryBackupTest, AnInvalidEntryIsNotBackedUpAndRaisesNoEvent)
{
    const auto id = backup->AddEntry(MakeEntry(temp.Path("no-such-source"), { temp.Sub("destination") }));

    backup->BackupFile(static_cast<int>(id));
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while(backup->IsInProgress() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);

    EXPECT_EQ(sink.Started(), 0) << "an entry that cannot be backed up must not announce a start";
    EXPECT_EQ(sink.Finished(), 0);
}

TEST_F(DirectoryBackupTest, AnIndexThatDoesNotExistStartsNothing)
{
    backup->BackupFile(-1);
    backup->BackupFile(7);

    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(sink.Started(), 0);
    EXPECT_FALSE(backup->IsInProgress());
}

TEST_F(DirectoryBackupTest, HashVerificationAcceptsAFaithfulCopy)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "one.txt", std::string(4096, 'a'));
    WriteFile(source / "nested" / "two.txt", std::string(1024, 'b'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }, {}, 0, /*calculate_hash=*/true));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_TRUE(sink.Last().success) << "a correct copy must not be reported as a hash mismatch";
    ASSERT_EQ(BackupsIn(destination).size(), 1u);
}

/* --- Rotation --- */

TEST_F(DirectoryBackupTest, OldBackupsAreRotatedAwayOnceTheLimitIsReached)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    // Distinct timestamps, so the three runs produce three directories.
    backup->SetBackupTimeFormat("_%Y_%m_%d %H_%M_%S");
    const auto id = backup->AddEntry(MakeEntry(source, { destination }, {}, /*max_backups=*/2));

    for(int run = 0; run < 3; ++run)
    {
        ASSERT_TRUE(RunBackup(static_cast<int>(id))) << "run " << run << " never finished";
        if(run < 2)
            std::this_thread::sleep_for(1100ms);  /* the format is second resolution */
    }

    EXPECT_LE(BackupsIn(destination).size(), 2u)
        << "rotation should have kept the destination at the configured limit";
    EXPECT_FALSE(BackupsIn(destination).empty());
}

TEST_F(DirectoryBackupTest, RotationLeavesDirectoriesThatAreNotOurBackupsAlone)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");
    WriteFile(destination / "somebody-elses-folder" / "keep.txt", "not ours");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }, {}, /*max_backups=*/1));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_TRUE(std::filesystem::exists(destination / "somebody-elses-folder" / "keep.txt"))
        << "rotation must only ever remove backups it made itself";
}

/* --- What the summary claims --- */

TEST_F(DirectoryBackupTest, ACancelledBackupDoesNotClaimToHaveCopiedTheWholeSource)
{
    // The counts used to come from measuring the source, so a backup that
    // copied almost nothing still reported every byte of it.
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    for(int index = 0; index < 400; ++index)
        WriteFile(source / ("file_" + std::to_string(index) + ".txt"), std::string(8192, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));

    /* DoBackup clears a stale cancel flag as it starts, so the request only
       counts once the copy is under way - which the progress text reports. */
    const auto started_by = std::chrono::steady_clock::now() + 40s;
    while(backup->GetCurrentFile().empty() && std::chrono::steady_clock::now() < started_by)
        std::this_thread::sleep_for(1ms);
    ASSERT_FALSE(backup->GetCurrentFile().empty()) << "the backup never got going";
    backup->RequestCancel();

    const auto deadline = std::chrono::steady_clock::now() + 40s;
    while(sink.Finished() == 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);

    ASSERT_EQ(sink.Finished(), 1);
    EXPECT_FALSE(sink.Last().success);
    EXPECT_EQ(sink.Last().bytes_copied, 0u) << "the partial copy was discarded, so nothing was kept";
    EXPECT_EQ(sink.Last().file_count, 0u);
    EXPECT_EQ(sink.Last().destination_count, 0u);
    EXPECT_TRUE(BackupsIn(destination).empty()) << "and nothing is left on disk";
}

TEST_F(DirectoryBackupTest, AFailedBackupNamesTheDestinationThatFailed)
{
    const auto source = temp.Sub("source");
    const auto working = temp.Sub("working");
    WriteFile(source / "file.txt", "content");

    // A file where a destination directory should be cannot be written into.
    const auto broken = temp.Path("broken");
    WriteFile(broken, "not a directory");

    const auto id = backup->AddEntry(MakeEntry(source, { working, broken }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_FALSE(sink.Last().success);
    EXPECT_EQ(sink.Last().destination_count, 1u) << "the working destination still got its copy";
    EXPECT_TRUE(sink.Last().destination.generic_string().starts_with(broken.generic_string()))
        << "the failure notification has to point at the destination that failed, got "
        << sink.Last().destination.generic_string();
}

TEST_F(DirectoryBackupTest, ABackupWithNoDestinationIsNotASuccess)
{
    const auto source = temp.Sub("source");
    WriteFile(source / "file.txt", "content");

    const auto id = backup->AddEntry(MakeEntry(source, {}));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_FALSE(sink.Last().success) << "a backup that went nowhere did not succeed";
    EXPECT_EQ(sink.Last().destination_count, 0u);
}

TEST_F(DirectoryBackupTest, TheSummaryCountsWhatReachedTheDestination)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "kept.txt", "12345");
    WriteFile(source / "nested" / "also-kept.txt", "678");
    WriteFile(source / "build" / "ignored.o", std::string(4096, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }, { "build" }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_TRUE(sink.Last().success);
    EXPECT_EQ(sink.Last().file_count, 2u);
    EXPECT_EQ(sink.Last().bytes_copied, 8u) << "ignored files are not copied and not counted";
}

/* --- Starting backups while one is running --- */

TEST_F(DirectoryBackupTest, StartingABackupDoesNotBlockTheCaller)
{
    // BackupFile is reached from the GUI thread. It used to wait on the
    // previous backup's future, freezing the interface for as long as that
    // backup took.
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    for(int index = 0; index < 300; ++index)
        WriteFile(source / ("file_" + std::to_string(index) + ".txt"), std::string(8192, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));

    const auto before = std::chrono::steady_clock::now();
    backup->BackupFile(static_cast<int>(id));
    const auto waited = std::chrono::steady_clock::now() - before;

    EXPECT_LT(waited, 1s) << "the second start has to return immediately";

    const auto deadline = std::chrono::steady_clock::now() + 40s;
    while(backup->IsInProgress() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(backup->IsInProgress());
}

TEST_F(DirectoryBackupTest, TwoBackupsAskedForInARowBothRun)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));
    backup->BackupFile(static_cast<int>(id));

    const auto deadline = std::chrono::steady_clock::now() + 40s;
    while(sink.Finished() < 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);

    EXPECT_EQ(sink.Started(), 2) << "a queued backup must not be dropped";
    EXPECT_EQ(sink.Finished(), 2);
    EXPECT_FALSE(backup->IsInProgress());
}

TEST_F(DirectoryBackupTest, AQueuedBackupIsReportedAsInProgressUntilItIsDone)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    // Large enough that the work cannot be over before the next line runs.
    for(int index = 0; index < 300; ++index)
        WriteFile(source / ("file_" + std::to_string(index) + ".txt"), std::string(8192, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));
    EXPECT_TRUE(backup->IsInProgress());

    const auto deadline = std::chrono::steady_clock::now() + 40s;
    while(backup->IsInProgress() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(backup->IsInProgress());
    EXPECT_EQ(sink.Finished(), 1);
}

TEST_F(DirectoryBackupTest, TearingDownWhileABackupRunsDoesNotUseTheStateItIsDestroying)
{
    // The worker reads the entry list, the progress text and the cancel flag.
    // The destructor has to stop it before any of those go.
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    for(int index = 0; index < 400; ++index)
        WriteFile(source / ("file_" + std::to_string(index) + ".txt"), std::string(8192, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));

    backup->SetEventSink(nullptr);
    owned.reset();
    backup = nullptr;  /* the fixture must not touch it again */
    SUCCEED() << "destruction joined the worker instead of racing it";
}

/* --- Compression --- */

namespace
{
// !\brief A backup entry that asks for compression.
[[nodiscard]] BackupEntry MakeCompressedEntry(std::filesystem::path from,
    std::vector<std::filesystem::path> to, int max_backups = 0)
{
    return BackupEntry(std::move(from), std::move(to), {}, max_backups,
        /*compress=*/true, /*calculate_hash=*/false, /*hash_buf_size=*/1);
}
}

TEST_F(DirectoryBackupTest, AnArchivedBackupReplacesTheDirectoryItWasMadeFrom)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    std::filesystem::path compressed;
    backup->SetCompressor([&](const std::filesystem::path& directory) {
        compressed = directory;
        WriteFile(directory.string() + ".7z", "archive");
        return true;
    });

    const auto id = backup->AddEntry(MakeCompressedEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_TRUE(sink.Last().success);
    EXPECT_EQ(sink.Last().destination_count, 1u);
    ASSERT_FALSE(compressed.empty()) << "the compressor was never asked to run";
    EXPECT_EQ(compressed.parent_path(), destination);
    EXPECT_FALSE(compressed.filename().string().ends_with(".incomplete"))
        << "compression runs on the finished backup, not on the staging copy";
    EXPECT_FALSE(std::filesystem::exists(compressed)) << "the copy is removed once archived";
    EXPECT_TRUE(std::filesystem::exists(compressed.string() + ".7z"));
}

TEST_F(DirectoryBackupTest, AFailedArchiveKeepsTheBackupAndIsReportedAsAFailure)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    backup->SetCompressor([](const std::filesystem::path&) { return false; });

    const auto id = backup->AddEntry(MakeCompressedEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_FALSE(sink.Last().success);
    ASSERT_EQ(BackupsIn(destination).size(), 1u)
        << "a backup that could not be archived is still a backup";
    EXPECT_EQ(ReadFile(BackupsIn(destination)[0] / "file.txt"), "content");
}

TEST_F(DirectoryBackupTest, ArchivedBackupsAreRotatedLikeAnyOther)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    backup->SetCompressor([](const std::filesystem::path& directory) {
        WriteFile(directory.string() + ".7z", "archive");
        return true;
    });

    const auto id = backup->AddEntry(MakeCompressedEntry(source, { destination }, /*max_backups=*/1));
    for(int run = 0; run < 2; ++run)
    {
        ASSERT_TRUE(RunBackup(static_cast<int>(id))) << "run " << run << " never finished";
        if(run == 0)
            std::this_thread::sleep_for(1100ms);  /* the format is second resolution */
    }

    int archives = 0;
    for(const auto& entry : std::filesystem::directory_iterator(destination))
        if(entry.path().extension() == ".7z")
            ++archives;
    EXPECT_EQ(archives, 1) << "the older archive should have been rotated away";
}

/* --- The configured backup name format --- */

TEST_F(DirectoryBackupTest, RotationFollowsACustomTimeFormat)
{
    // Rotation used to recognise only the default timestamp shape, so changing
    // the format silently stopped it and backups piled up for ever.
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    backup->SetBackupTimeFormat("_%Y%m%d%H%M%S");
    const auto id = backup->AddEntry(MakeEntry(source, { destination }, {}, /*max_backups=*/1));

    for(int run = 0; run < 2; ++run)
    {
        ASSERT_TRUE(RunBackup(static_cast<int>(id))) << "run " << run << " never finished";
        if(run == 0)
            std::this_thread::sleep_for(1100ms);  /* the format is second resolution */
    }

    EXPECT_EQ(BackupsIn(destination).size(), 1u)
        << "the older backup should have been rotated away under the custom format";
}

TEST_F(DirectoryBackupTest, ATimeFormatWithNoTimeInItRefusesToOverwriteTheFirstBackup)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    backup->SetBackupTimeFormat("");
    const auto id = backup->AddEntry(MakeEntry(source, { destination }));

    ASSERT_TRUE(RunBackup(static_cast<int>(id)));
    EXPECT_TRUE(sink.Last().success);
    ASSERT_EQ(BackupsIn(destination).size(), 1u);

    ASSERT_TRUE(RunBackup(static_cast<int>(id)));
    EXPECT_FALSE(sink.Last().success)
        << "every backup would be called the same, so the second cannot be written";
    EXPECT_EQ(BackupsIn(destination).size(), 1u);
    EXPECT_EQ(ReadFile(BackupsIn(destination)[0] / "file.txt"), "content")
        << "the backup that was already there must be left alone";
}

/* --- Cancellation --- */

TEST_F(DirectoryBackupTest, ACancelledBackupIsReportedAsUnsuccessful)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");

    // Enough files that the cancel lands while the copy is still walking them.
    for(int index = 0; index < 400; ++index)
        WriteFile(source / ("file_" + std::to_string(index) + ".txt"), std::string(4096, 'x'));

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    backup->BackupFile(static_cast<int>(id));
    backup->RequestCancel();

    const auto deadline = std::chrono::steady_clock::now() + 20s;
    while(sink.Finished() == 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);

    ASSERT_EQ(sink.Finished(), 1) << "a cancelled backup still has to report that it ended";
    EXPECT_TRUE(backup->GetCurrentFile().empty()) << "the progress text is cleared when it ends";
}

TEST_F(DirectoryBackupTest, TheCancelFlagIsClearedWhenTheNextBackupStarts)
{
    const auto source = temp.Sub("source");
    const auto destination = temp.Sub("destination");
    WriteFile(source / "file.txt", "content");

    backup->RequestCancel();
    EXPECT_TRUE(backup->IsCancelled());

    const auto id = backup->AddEntry(MakeEntry(source, { destination }));
    ASSERT_TRUE(RunBackup(static_cast<int>(id)));

    EXPECT_FALSE(backup->IsCancelled()) << "a stale cancel must not stop the next backup";
    EXPECT_TRUE(sink.Last().success);
    ASSERT_EQ(BackupsIn(destination).size(), 1u);
}
