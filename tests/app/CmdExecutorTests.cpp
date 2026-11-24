// Tests for the command executor.
//
// CmdExecutor is one of the few classes in this project that was designed for
// injection from the start: it takes an ICommandRunner and an
// ICommandTextResolver, so what it decides to run can be observed without
// anything actually being launched. Nothing here starts a process.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
// !\brief Records what would have been launched instead of launching it.
class RecordingCommandRunner final : public ICommandRunner
{
public:
    struct Started
    {
        std::string command;
        bool hidden = false;
        bool operator==(const Started&) const = default;
    };

    bool Start(std::string_view command, bool hidden) override
    {
        started.push_back({ std::string(command), hidden });
        return succeed;
    }

    std::vector<Started> started;
    bool succeed = true;
};

// !\brief Hands back the command text unchanged, and remembers what it saw.
class PassThroughResolver final : public ICommandTextResolver
{
public:
    std::string Resolve(std::string_view command_name, std::string_view configured_command) const override
    {
        resolved.push_back({ std::string(command_name), std::string(configured_command) });
        return prefix + std::string(configured_command);
    }

    struct Resolution
    {
        std::string name;
        std::string command;
    };

    mutable std::vector<Resolution> resolved;
    std::string prefix;
};

// !\brief Records the reload callbacks the GUI would receive.
class RecordingCmdHelper final : public ICmdHelper
{
public:
    void OnPreReload(std::uint8_t page) override { pre_reload.push_back(page); }

    void OnPreReloadColumns(std::uint8_t pages, std::uint8_t cols) override
    {
        pre_reload_columns.push_back({ pages, cols });
    }

    void OnCommandLoaded(std::uint8_t page, std::uint8_t col, CommandTypes cmd) override
    {
        loaded.push_back({ page, col });
        if(std::holds_alternative<Separator>(cmd))
            ++separators_loaded;
        else
            ++commands_loaded;
    }

    void OnPostReload(std::uint8_t page, std::uint8_t cols, CommandPageNames& names,
        CommandPageNames& icons) override
    {
        post_reload.push_back({ page, cols });
        last_names = names;
        last_icons = icons;
    }

    std::vector<std::uint8_t> pre_reload;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> pre_reload_columns;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> loaded;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> post_reload;
    CommandPageNames last_names;
    CommandPageIcons last_icons;
    int commands_loaded = 0;
    int separators_loaded = 0;
};

class ScopedWorkingDirectory
{
public:
    ScopedWorkingDirectory() :
        m_previous(std::filesystem::current_path()),
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-cmd-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
        std::filesystem::current_path(m_path);
    }

    ~ScopedWorkingDirectory()
    {
        std::error_code ec;
        std::filesystem::current_path(m_previous, ec);
        std::filesystem::remove_all(m_path, ec);
    }

private:
    std::filesystem::path m_previous;
    std::filesystem::path m_path;
};

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
}

[[nodiscard]] Command MakeCommand(const std::string& name, const std::string& cmd,
    bool hide_console = false)
{
    return Command(name, cmd, "", hide_console, 0x33FF33, 0xFFFFFF, false, "", 1.0f);
}

// !\brief Two pages of two columns each, so page and column indices are distinguishable.
[[nodiscard]] CommandStorage EmptyStorage(std::size_t pages, std::size_t columns)
{
    return CommandStorage(pages, std::vector<std::vector<CommandTypes>>(columns));
}

class CmdExecutorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        executor = std::make_unique<CmdExecutor>(runner, resolver);
        executor->GetCommands() = EmptyStorage(2, 2);
        executor->GetPageNames() = { "First", "Second" };
        executor->GetPageIcons() = { "wxART_HARDDISK", "wxART_FOLDER" };
    }

    RecordingCommandRunner runner;
    PassThroughResolver resolver;
    std::unique_ptr<CmdExecutor> executor;
};
}

/* --- Running a command --- */

TEST_F(CmdExecutorTest, ExecutingACommandSendsTheResolvedTextToTheRunner)
{
    Command command = MakeCommand("Ping", "ping 127.0.0.1", /*hide_console=*/true);
    resolver.prefix = "cmd /c ";

    executor->Execute(command);

    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "cmd /c ping 127.0.0.1")
        << "the runner gets what the resolver produced, not the raw configuration";
    EXPECT_TRUE(runner.started[0].hidden) << "the hidden-console flag has to reach the runner";

    ASSERT_EQ(resolver.resolved.size(), 1u);
    EXPECT_EQ(resolver.resolved[0].name, "Ping") << "the resolver is told which command it is";
    EXPECT_EQ(resolver.resolved[0].command, "ping 127.0.0.1");
}

TEST_F(CmdExecutorTest, ARunnerThatFailsToStartDoesNotTakeTheCallerDown)
{
    runner.succeed = false;
    Command command = MakeCommand("Broken", "no-such-program");

    executor->Execute(command);

    EXPECT_EQ(runner.started.size(), 1u) << "the attempt is still made and reported";
}

TEST_F(CmdExecutorTest, ExecutingByNameFindsTheCommandOnTheNamedPage)
{
    executor->AddCommand(1, 1, MakeCommand("First page command", "echo one"));
    executor->AddCommand(2, 1, MakeCommand("Second page command", "echo two"));
    executor->AddCommand(2, 2, MakeCommand("Also second", "echo three"));

    executor->ExecuteByName("Second", "Also second");

    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "echo three");
}

TEST_F(CmdExecutorTest, ExecutingByNameRunsNothingWhenThePageOrCommandDoesNotExist)
{
    executor->AddCommand(1, 1, MakeCommand("Known", "echo one"));

    executor->ExecuteByName("No such page", "Known");
    executor->ExecuteByName("First", "No such command");

    EXPECT_TRUE(runner.started.empty());
}

TEST_F(CmdExecutorTest, ASeparatorOnThePageIsSteppedOverRatherThanExecuted)
{
    executor->AddSeparator(1, 1, Separator(4));
    executor->AddCommand(1, 1, MakeCommand("After separator", "echo one"));

    executor->ExecuteByName("First", "After separator");

    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "echo one");
}

/* --- Parameters --- */

TEST_F(CmdExecutorTest, ACommandWithoutParametersHasNone)
{
    Command command = MakeCommand("Plain", "echo hello");
    EXPECT_TRUE(command.m_params.empty());
}

TEST_F(CmdExecutorTest, TheDefaultsInsideAParameterPlaceholderAreUsedWhenNothingWasEntered)
{
    Command command = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})] -n [({PARAM:3})]");

    ASSERT_EQ(command.m_params.size(), 2u);
    EXPECT_EQ(command.m_params[0], "127.0.0.1");
    EXPECT_EQ(command.m_params[1], "3");

    executor->Execute(command);
    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "ping 127.0.0.1 -n 3");
}

TEST_F(CmdExecutorTest, EnteredParametersReplaceTheDefaultsInTheExecutedCommand)
{
    Command command = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})] -n [({PARAM:3})]");
    command.m_params[0] = "192.168.0.1";
    command.m_params[1] = "10";

    executor->Execute(command);

    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "ping 192.168.0.1 -n 10");
}

TEST_F(CmdExecutorTest, SavingParametersWritesThemBackIntoTheStoredCommandText)
{
    Command command = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})]");
    command.m_params[0] = "10.0.0.1";

    command.SaveParametersToString();

    EXPECT_EQ(command.GetCmd(), "ping [({PARAM:10.0.0.1})]")
        << "the entered value has to become the new default";

    Command reloaded = MakeCommand("Ping", command.GetCmd());
    ASSERT_EQ(reloaded.m_params.size(), 1u);
    EXPECT_EQ(reloaded.m_params[0], "10.0.0.1");
}

TEST_F(CmdExecutorTest, SavingWritesEveryParameterBackNotJustTheFirst)
{
    Command command = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})] -n [({PARAM:3})]");
    ASSERT_EQ(command.m_params.size(), 2u);
    command.m_params[0] = "192.168.0.1";
    command.m_params[1] = "10";

    command.SaveParametersToString();

    EXPECT_EQ(command.GetCmd(), "ping [({PARAM:192.168.0.1})] -n [({PARAM:10})]");
}

TEST_F(CmdExecutorTest, SubstitutionHandlesValuesLongerAndShorterThanTheirDefaults)
{
    Command command = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})] -n [({PARAM:3})]");
    command.m_params[0] = "a";
    command.m_params[1] = "1000000";

    executor->Execute(command);

    ASSERT_EQ(runner.started.size(), 1u);
    EXPECT_EQ(runner.started[0].command, "ping a -n 1000000");
}

TEST_F(CmdExecutorTest, ACopiedCommandGetsItsOwnParameters)
{
    Command original = MakeCommand("Ping", "ping [({PARAM:127.0.0.1})]");
    Command copy = original;

    copy.m_params[0] = "10.0.0.1";

    EXPECT_EQ(original.m_params[0], "127.0.0.1")
        << "editing a copy must not change the command it came from";
}

/* --- Pages and columns --- */

TEST_F(CmdExecutorTest, ACommandIsAddedToThePageAndColumnItNames)
{
    executor->AddCommand(2, 1, MakeCommand("Target", "echo target"));

    EXPECT_TRUE(executor->GetCommands()[0][0].empty());
    EXPECT_TRUE(executor->GetCommands()[0][1].empty());
    EXPECT_EQ(executor->GetCommands()[1][0].size(), 1u) << "page 2, column 1 is index [1][0]";
    EXPECT_TRUE(executor->GetCommands()[1][1].empty());
}

TEST_F(CmdExecutorTest, AnAddToAPageOrColumnThatDoesNotExistIsRefused)
{
    executor->AddCommand(0, 1, MakeCommand("Zero page", "echo"));
    executor->AddCommand(1, 0, MakeCommand("Zero column", "echo"));
    executor->AddCommand(9, 1, MakeCommand("Beyond the last page", "echo"));
    executor->AddCommand(1, 9, MakeCommand("Beyond the last column", "echo"));

    for(const auto& page : executor->GetCommands())
        for(const auto& column : page)
            EXPECT_TRUE(column.empty()) << "an out of range add must not land anywhere";
}

TEST_F(CmdExecutorTest, AddingAndDeletingColumnsKeepsTheOtherColumnsInOrder)
{
    executor->AddCommand(1, 1, MakeCommand("A", "echo a"));
    executor->AddCommand(1, 2, MakeCommand("B", "echo b"));

    executor->AddCol(0, 1);  /* a new, empty column between A and B */

    ASSERT_EQ(executor->GetCommands()[0].size(), 3u);
    EXPECT_EQ(executor->GetCommands()[0][0].size(), 1u);
    EXPECT_TRUE(executor->GetCommands()[0][1].empty());
    EXPECT_EQ(executor->GetCommands()[0][2].size(), 1u);

    executor->DeleteCol(0, 1);
    ASSERT_EQ(executor->GetCommands()[0].size(), 2u);
    EXPECT_EQ(executor->GetCommands()[0][0].size(), 1u);
    EXPECT_EQ(executor->GetCommands()[0][1].size(), 1u);
}

TEST_F(CmdExecutorTest, AddingAPageInsertsItsNameAndIconAtTheSameIndex)
{
    executor->AddPage(0, 1);

    ASSERT_EQ(executor->GetCommands().size(), 3u);
    ASSERT_EQ(executor->GetPageNames().size(), 3u);
    ASSERT_EQ(executor->GetPageIcons().size(), 3u);
    EXPECT_EQ(executor->GetPageNames()[0], "First");
    EXPECT_EQ(executor->GetPageNames()[1], "New Page");
    EXPECT_EQ(executor->GetPageNames()[2], "Second")
        << "the page list and the command storage have to stay aligned";
}

TEST_F(CmdExecutorTest, CopyingAPageDuplicatesItsCommandsRatherThanSharingThem)
{
    executor->AddCommand(1, 1, MakeCommand("Original", "echo original"));

    executor->CopyPage(0, 1);

    ASSERT_EQ(executor->GetCommands().size(), 3u);
    ASSERT_EQ(executor->GetCommands()[1][0].size(), 1u);
    EXPECT_EQ(executor->GetPageNames()[1], "First") << "a copied page keeps the name it came from";

    // Editing the copy must leave the original alone.
    auto& copied = std::get<std::shared_ptr<Command>>(executor->GetCommands()[1][0][0]);
    auto& original = std::get<std::shared_ptr<Command>>(executor->GetCommands()[0][0][0]);
    EXPECT_NE(copied.get(), original.get()) << "the copy shares the command object with the original";

    copied->SetName("Renamed");
    EXPECT_EQ(original->GetName(), "Original");
}

TEST_F(CmdExecutorTest, DeletingAPageRemovesItsNameAndIconToo)
{
    executor->AddCommand(2, 1, MakeCommand("On second", "echo two"));

    executor->DeletePage(0);

    ASSERT_EQ(executor->GetCommands().size(), 1u);
    ASSERT_EQ(executor->GetPageNames().size(), 1u);
    ASSERT_EQ(executor->GetPageIcons().size(), 1u);
    EXPECT_EQ(executor->GetPageNames()[0], "Second");
    EXPECT_EQ(executor->GetCommands()[0][0].size(), 1u) << "the surviving page kept its commands";
}

/* --- The command file --- */

TEST_F(CmdExecutorTest, PageAndColumnEditsOutsideTheLoadedRangeAreRefused)
{
	/* AddItem has always bounds-checked its 1-based page and column. The five
	   0-based page and column methods indexed straight into the vectors, so a
	   stale notebook selection was undefined behaviour rather than a refusal. */
	const auto pages_before = executor->GetCommands().size();
	const auto names_before = executor->GetPageNames().size();
	ASSERT_GT(pages_before, 0u);

	constexpr std::uint8_t past_the_end = 250;

	executor->DeletePage(past_the_end);
	executor->CopyPage(past_the_end, 0);
	executor->CopyPage(0, past_the_end);
	executor->AddPage(0, past_the_end);
	executor->AddCol(past_the_end, 0);
	executor->AddCol(0, past_the_end);
	executor->DeleteCol(past_the_end, 0);
	executor->DeleteCol(0, past_the_end);

	EXPECT_EQ(executor->GetCommands().size(), pages_before);
	EXPECT_EQ(executor->GetPageNames().size(), names_before);
	EXPECT_EQ(executor->GetPageIcons().size(), names_before)
		<< "the three page vectors have to stay the same length";
}

TEST_F(CmdExecutorTest, InsertingOnePastTheEndIsStillAllowed)
{
	/* The guard refuses dest_index > size, not dest_index == size: appending
	   is a legitimate insert position and AddPage is called with it. */
	const auto pages_before = executor->GetCommands().size();

	executor->AddPage(0, static_cast<std::uint8_t>(pages_before));

	EXPECT_EQ(executor->GetCommands().size(), pages_before + 1);
	EXPECT_EQ(executor->GetPageNames().size(), pages_before + 1);
	EXPECT_EQ(executor->GetPageIcons().size(), pages_before + 1);
}

TEST_F(CmdExecutorTest, ACommandFileSurvivesASaveAndLoadRoundTrip)
{
    ScopedWorkingDirectory scope;

    Command styled("Styled", "echo <hello> & goodbye", "wxART_TICK_MARK", true,
        0xFF0000, 0x123456, true, "Consolas", 2.5f, LogicalSize{ 120, 40 }, true, false);
    executor->AddCommand(1, 1, styled);
    executor->AddSeparator(1, 2, Separator(7));
    executor->AddCommand(2, 1, MakeCommand("Plain", "echo plain"));

    ASSERT_TRUE(executor->Save("round_trip.xml"));

    CmdExecutor reloaded(runner, resolver);
    ASSERT_TRUE(reloaded.ReloadCommandsFromFile("round_trip.xml"));

    ASSERT_EQ(reloaded.GetCommands().size(), 2u);
    ASSERT_EQ(reloaded.GetPageNames().size(), 2u);
    EXPECT_EQ(reloaded.GetPageNames()[0], "First");
    EXPECT_EQ(reloaded.GetPageIcons()[1], "wxART_FOLDER");

    ASSERT_EQ(reloaded.GetCommands()[0][0].size(), 1u);
    const auto& command = std::get<std::shared_ptr<Command>>(reloaded.GetCommands()[0][0][0]);
    EXPECT_EQ(command->GetName(), "Styled");
    EXPECT_EQ(command->GetCmd(), "echo <hello> & goodbye")
        << "XML special characters have to survive the escaping";
    EXPECT_EQ(command->GetIcon(), "wxART_TICK_MARK");
    EXPECT_TRUE(command->IsConsoleHidden());
    EXPECT_EQ(command->GetColor(), 0xFF0000u) << "the text colour used to be dropped on save";
    EXPECT_EQ(command->GetBackgroundColor(), 0x123456u);
    EXPECT_TRUE(command->IsBold());
    EXPECT_EQ(command->GetFontFace(), "Consolas");
    EXPECT_FLOAT_EQ(command->GetScale(), 2.5f);
    EXPECT_TRUE(command->IsUsingSizer());
    EXPECT_EQ(command->GetMinSize().width, 120);
    EXPECT_EQ(command->GetMinSize().height, 40);

    ASSERT_EQ(reloaded.GetCommands()[0][1].size(), 1u);
    ASSERT_TRUE(std::holds_alternative<Separator>(reloaded.GetCommands()[0][1][0]));
    EXPECT_EQ(std::get<Separator>(reloaded.GetCommands()[0][1][0]).width, 7);
}

TEST_F(CmdExecutorTest, SavingToATemporaryFileAndReloadingLeavesNoFileBehind)
{
    ScopedWorkingDirectory scope;
    executor->AddCommand(1, 1, MakeCommand("Kept", "echo kept"));

    ASSERT_TRUE(executor->SaveToTempAndReload());

    EXPECT_FALSE(std::filesystem::exists("temp_cmds.xml")) << "the scratch file has to be cleaned up";
    ASSERT_EQ(executor->GetCommands().size(), 2u);
    ASSERT_EQ(executor->GetCommands()[0][0].size(), 1u);
}

TEST_F(CmdExecutorTest, LoadingReportsEveryPageColumnAndCommandToTheMediator)
{
    ScopedWorkingDirectory scope;
    WriteFile("Cmds.xml", R"(<Commands>
	<Pages>1</Pages>
	<Page_1 name="Board" icon="wxART_HARDDISK">
		<Columns>2</Columns>
		<Col_1>
			<Cmd><Name>One</Name><Execute>echo one</Execute></Cmd>
			<Separator>5</Separator>
		</Col_1>
		<Col_2>
			<Cmd><Name>Two</Name><Execute>echo two</Execute></Cmd>
		</Col_2>
	</Page_1>
</Commands>)");

    RecordingCmdHelper helper;
    executor->SetMediator(&helper);
    executor->GetCommands().clear();
    executor->GetPageNames().clear();
    executor->GetPageIcons().clear();

    ASSERT_TRUE(executor->ReloadCommandsFromFile("Cmds.xml"));

    EXPECT_EQ(helper.pre_reload, (std::vector<std::uint8_t>{ 1 }));
    ASSERT_EQ(helper.pre_reload_columns.size(), 1u);
    EXPECT_EQ(helper.pre_reload_columns[0].second, 2) << "the column count is announced before loading";
    EXPECT_EQ(helper.commands_loaded, 2);
    EXPECT_EQ(helper.separators_loaded, 1);
    ASSERT_EQ(helper.post_reload.size(), 1u);
    EXPECT_EQ(helper.last_names, (CommandPageNames{ "Board" }));
}

namespace
{
// !\brief The same command, written in each of the two spellings <Cmd> accepts.
constexpr const char* kElementSpelling = R"(<Commands>
	<Pages>1</Pages>
	<Page_1 name="Board" icon="wxART_HARDDISK">
		<Columns>1</Columns>
		<Col_1>
			<Cmd>
				<Name>Styled</Name>
				<Execute>echo hello</Execute>
				<Icon>wxART_TICK_MARK</Icon>
				<Hidden>true</Hidden>
				<Color>#FF0000</Color>
				<BackgroundColor>#123456</BackgroundColor>
				<Bold>true</Bold>
				<FontFace>Consolas</FontFace>
				<Scale>2.5</Scale>
				<UseSizer>true</UseSizer>
				<AddToPrevSizer>false</AddToPrevSizer>
				<MinSize>120,40</MinSize>
			</Cmd>
		</Col_1>
	</Page_1>
</Commands>)";

constexpr const char* kAttributeSpelling = R"(<Commands>
	<Pages>1</Pages>
	<Page_1 name="Board" icon="wxART_HARDDISK">
		<Columns>1</Columns>
		<Col_1>
			<Cmd name="Styled" icon="wxART_TICK_MARK" hidden="true" color="#FF0000"
				bg_color="#123456" bold="true" font_face="Consolas" scale="2.5"
				use_sizer="true" add_to_prev_sizer="false" min_size="120,40">echo hello</Cmd>
		</Col_1>
	</Page_1>
</Commands>)";
}

TEST_F(CmdExecutorTest, BothSpellingsOfACommandLoadToTheSameThing)
{
	/* A <Cmd> may carry its attributes as child elements or as XML attributes.
	   The loader read all eleven fields twice, once per spelling, and only the
	   element spelling was covered here - so half of it was untested. */
	ScopedWorkingDirectory scope;

	const auto load = [this](const char* xml, const char* file)
	{
		WriteFile(file, xml);
		CmdExecutor loaded(runner, resolver);
		EXPECT_TRUE(loaded.ReloadCommandsFromFile(file));
		return loaded;
	};

	auto from_elements = load(kElementSpelling, "elements.xml");
	auto from_attributes = load(kAttributeSpelling, "attributes.xml");

	ASSERT_EQ(from_elements.GetCommands().size(), 1u);
	ASSERT_EQ(from_attributes.GetCommands().size(), 1u);
	ASSERT_EQ(from_elements.GetCommands()[0][0].size(), 1u);
	ASSERT_EQ(from_attributes.GetCommands()[0][0].size(), 1u);

	const auto& a = *std::get<std::shared_ptr<Command>>(from_elements.GetCommands()[0][0][0]);
	const auto& b = *std::get<std::shared_ptr<Command>>(from_attributes.GetCommands()[0][0][0]);

	EXPECT_EQ(a.GetName(), b.GetName());
	EXPECT_EQ(a.GetCmd(), b.GetCmd());
	EXPECT_EQ(a.GetIcon(), b.GetIcon());
	EXPECT_EQ(a.IsConsoleHidden(), b.IsConsoleHidden());
	EXPECT_EQ(a.GetColor(), b.GetColor());
	EXPECT_EQ(a.GetBackgroundColor(), b.GetBackgroundColor());
	EXPECT_EQ(a.IsBold(), b.IsBold());
	EXPECT_EQ(a.GetFontFace(), b.GetFontFace());
	EXPECT_FLOAT_EQ(a.GetScale(), b.GetScale());
	EXPECT_EQ(a.IsUsingSizer(), b.IsUsingSizer());
	EXPECT_EQ(a.GetMinSize().width, b.GetMinSize().width);
	EXPECT_EQ(a.GetMinSize().height, b.GetMinSize().height);

	/* And that both actually carry the values, rather than agreeing on
	   defaults because neither spelling was understood. */
	EXPECT_EQ(a.GetName(), "Styled");
	EXPECT_EQ(a.GetCmd(), "echo hello");
	EXPECT_EQ(a.GetIcon(), "wxART_TICK_MARK");
	EXPECT_TRUE(a.IsConsoleHidden());
	EXPECT_EQ(a.GetColor(), 0xFF0000u);
	EXPECT_EQ(a.GetBackgroundColor(), 0x123456u);
	EXPECT_TRUE(a.IsBold());
	EXPECT_EQ(a.GetFontFace(), "Consolas");
	EXPECT_FLOAT_EQ(a.GetScale(), 2.5f);
	EXPECT_TRUE(a.IsUsingSizer());
	EXPECT_EQ(a.GetMinSize().width, 120);
	EXPECT_EQ(a.GetMinSize().height, 40);
}

TEST_F(CmdExecutorTest, ACommandFileThatIsNotThereIsReportedRatherThanInventingOne)
{
    ScopedWorkingDirectory scope;

    EXPECT_FALSE(executor->ReloadCommandsFromFile("no_such_file.xml"));
    EXPECT_FALSE(std::filesystem::exists("Cmds.xml"))
        << "loading some other file must not create the default one";
}

TEST_F(CmdExecutorTest, AMissingDefaultCommandFileIsCreatedAndIsItselfLoadable)
{
    ScopedWorkingDirectory scope;
    ASSERT_FALSE(std::filesystem::exists("Cmds.xml"));

    executor->GetCommands().clear();
    executor->GetPageNames().clear();
    executor->GetPageIcons().clear();
    ASSERT_TRUE(executor->ReloadCommandsFromFile("Cmds.xml"));

    EXPECT_TRUE(std::filesystem::exists("Cmds.xml"));
    EXPECT_FALSE(executor->GetCommands().empty()) << "the default file has to contain usable pages";
    EXPECT_EQ(executor->GetCommands().size(), executor->GetPageNames().size());
}

TEST_F(CmdExecutorTest, AMalformedCommandFileIsReportedRatherThanThrowing)
{
    ScopedWorkingDirectory scope;

    WriteFile("truncated.xml", "<Commands><Pages>1</Pages><Page_1");
    EXPECT_FALSE(executor->ReloadCommandsFromFile("truncated.xml"));

    WriteFile("no_pages.xml", "<Commands></Commands>");
    EXPECT_FALSE(executor->ReloadCommandsFromFile("no_pages.xml"));

    WriteFile("no_name.xml", "<Commands><Pages>1</Pages><Page_1><Columns>1</Columns></Page_1></Commands>");
    EXPECT_FALSE(executor->ReloadCommandsFromFile("no_name.xml"))
        << "a page without a name attribute must be reported";
}

TEST_F(CmdExecutorTest, APageCountLargerThanThePagesPresentStopsAtTheLastRealOne)
{
    ScopedWorkingDirectory scope;
    WriteFile("short.xml", R"(<Commands>
	<Pages>3</Pages>
	<Page_1 name="Only" icon="wxART_HARDDISK">
		<Columns>1</Columns>
		<Col_1><Cmd><Name>One</Name><Execute>echo one</Execute></Cmd></Col_1>
	</Page_1>
</Commands>)");

    executor->GetCommands().clear();
    executor->GetPageNames().clear();
    executor->GetPageIcons().clear();
    ASSERT_TRUE(executor->ReloadCommandsFromFile("short.xml"));

    EXPECT_EQ(executor->GetCommands().size(), 1u);
    EXPECT_EQ(executor->GetPageNames().size(), 1u);
}

TEST_F(CmdExecutorTest, AnEmptyPageIconFallsBackToTheDefaultOne)
{
    ScopedWorkingDirectory scope;
    WriteFile("no_icon.xml", R"(<Commands>
	<Pages>1</Pages>
	<Page_1 name="Board" icon="">
		<Columns>1</Columns>
		<Col_1><Cmd><Name>One</Name><Execute>echo one</Execute></Cmd></Col_1>
	</Page_1>
</Commands>)");

    executor->GetCommands().clear();
    executor->GetPageNames().clear();
    executor->GetPageIcons().clear();
    ASSERT_TRUE(executor->ReloadCommandsFromFile("no_icon.xml"));

    ASSERT_EQ(executor->GetPageIcons().size(), 1u);
    EXPECT_EQ(executor->GetPageIcons()[0], "wxART_HARDDISK");
}

TEST_F(CmdExecutorTest, TheCommandFileThisProjectShipsIsUnderstood)
{
    executor->GetCommands().clear();
    executor->GetPageNames().clear();
    executor->GetPageIcons().clear();

    const auto path = (std::filesystem::path(WINDOWSHELPER_SOURCE_DIR) / "Cmds.xml").generic_string();
    ASSERT_TRUE(executor->ReloadCommandsFromFile(path.c_str()));

    ASSERT_FALSE(executor->GetCommands().empty()) << "the shipped example defines no page";
    EXPECT_EQ(executor->GetCommands().size(), executor->GetPageNames().size());
    EXPECT_EQ(executor->GetCommands().size(), executor->GetPageIcons().size());

    for(const auto& page : executor->GetCommands())
        for(const auto& column : page)
            for(const auto& item : column)
                if(const auto* command = std::get_if<std::shared_ptr<Command>>(&item))
                {
                    EXPECT_FALSE((*command)->GetCmd().empty()) << "a command with nothing to run";
                }
}
