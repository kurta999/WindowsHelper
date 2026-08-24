// Tests for the alarm handler.
//
// The handler used to reach into the wxWidgets main frame for the duration
// dialog, into CustomMacro to fire a macro, and its XML loader registered
// hotkeys as a side effect of parsing a file. All three now go through
// IAlarmPrompt and IAlarmEventSink, which is what lets these tests exist.
//
// The countdown is driven by Tick() rather than by the worker thread, so an
// alarm with an hour on the clock is one loop rather than an hour of waiting.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
using namespace std::chrono_literals;

// !\brief A prompt that answers with whatever the test told it to.
class ScriptedPrompt final : public IAlarmPrompt
{
public:
    std::string AskForDuration(bool pump_timer_once) override
    {
        ++call_count;
        last_pump_timer_once = pump_timer_once;
        return answer;
    }

    std::string answer = "1m";
    int call_count = 0;
    bool last_pump_timer_once = false;
};

// !\brief Records everything the handler reports to the application.
class RecordingAlarmSink final : public IAlarmEventSink
{
public:
    struct Armed
    {
        std::string name;
        std::chrono::seconds duration;
        bool operator==(const Armed&) const = default;
    };

    void OnAlarmLoaded(const AlarmEntry& entry) override
    {
        loaded.push_back({ entry.name, entry.trigger_key, entry.execute });
    }

    void OnAlarmArmed(const std::string& name, std::chrono::seconds duration) override
    {
        armed.push_back({ name, duration });
    }

    void OnAlarmTriggered(const std::string& name) override { triggered.push_back(name); }

    void OnAlarmMacroRequested(const std::string& trigger_key) override
    {
        macro_requests.push_back(trigger_key);
    }

    struct Loaded
    {
        std::string name;
        std::string trigger_key;
        std::string execute;
    };

    std::vector<Loaded> loaded;
    std::vector<Armed> armed;
    std::vector<std::string> triggered;
    std::vector<std::string> macro_requests;
};

// !\brief Hands out a fixed set of alarms without touching a file.
class InMemoryAlarmLoader final : public IAlarmEntryLoader
{
public:
    struct Seed
    {
        std::string name;
        AlarmTrigger trigger{ AlarmTrigger::Macro };
        std::string key;
        std::string execute;
        bool show_dialog{ true };
    };

    void Add(const std::string& name, AlarmTrigger trigger, const std::string& key,
        const std::string& execute = "CMD[echo hi]")
    {
        seeds.push_back(Seed{ name, trigger, key, execute, true });
    }

    bool Load(const std::filesystem::path&, std::vector<std::unique_ptr<AlarmEntry>>& e) override
    {
        ++load_count;
        if(fail_load)
            return false;
        for(const auto& seed : seeds)
            e.push_back(std::make_unique<AlarmEntry>(seed.name, seed.trigger, seed.key,
                seed.execute, seed.show_dialog));
        return true;
    }

    bool Save(const std::filesystem::path& path, std::vector<std::unique_ptr<AlarmEntry>>& e) const override
    {
        ++save_count;
        last_saved_path = path;
        last_saved_count = e.size();
        return !fail_save;
    }

    std::vector<Seed> seeds;
    bool fail_load = false;
    bool fail_save = false;
    int load_count = 0;
    mutable int save_count = 0;
    mutable std::filesystem::path last_saved_path;
    mutable std::size_t last_saved_count = 0;
};

// !\brief A scratch directory that cleans itself up.
class ScopedTempDirectory
{
public:
    ScopedTempDirectory() :
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-alarm-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    [[nodiscard]] std::filesystem::path File(const std::string& name) const { return m_path / name; }

private:
    std::filesystem::path m_path;
};

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
}

// !\brief Builds a handler and loads its alarms, without starting the worker.
class AlarmTest : public ::testing::Test
{
protected:
    void MakeHandler()
    {
        handler = std::make_unique<AlarmEntryHandler>(loader, &prompt, &sink);
        ASSERT_TRUE(handler->Load());
    }

    [[nodiscard]] AlarmEntry* Alarm(std::size_t index)
    {
        return handler->WithModel([&](AlarmEntryHandler::Model& model) -> AlarmEntry*
        {
            return index < model.entries.size() ? model.entries[index].get() : nullptr;
        });
    }

    [[nodiscard]] std::size_t AlarmCount()
    {
        return handler->WithModel([](AlarmEntryHandler::Model& model)
        {
            return model.entries.size();
        });
    }

    InMemoryAlarmLoader loader;
    ScriptedPrompt prompt;
    RecordingAlarmSink sink;
    std::unique_ptr<AlarmEntryHandler> handler;
};
}

/* --- Trigger names --- */

TEST(AlarmTriggerTest, TheTriggerNamesUsedInTheXmlRoundTrip)
{
    EXPECT_EQ(AlarmStringToTrigger("macro"), AlarmTrigger::Macro);
    EXPECT_EQ(AlarmStringToTrigger("gui"), AlarmTrigger::Gui);
    EXPECT_EQ(AlarmTriggerToString(AlarmTrigger::Macro), "macro");
    EXPECT_EQ(AlarmTriggerToString(AlarmTrigger::Gui), "gui");

    for(const auto trigger : { AlarmTrigger::Macro, AlarmTrigger::Gui })
        EXPECT_EQ(AlarmStringToTrigger(AlarmTriggerToString(trigger)), trigger);
}

TEST(AlarmTriggerTest, AnUnknownTriggerNameIsInvalidRatherThanADefault)
{
    for(const char* name : { "", "Macro", "GUI", "timer", "gui " })
        EXPECT_EQ(AlarmStringToTrigger(name), AlarmTrigger::Invalid) << "accepted '" << name << "'";
    EXPECT_EQ(AlarmTriggerToString(AlarmTrigger::Invalid), "Invalid");
}

/* --- Duration parsing --- */

TEST(AlarmDurationTest, TheFormatTheDurationDialogAsksForIsAccepted)
{
    // AlarmPanel prompts with "Enter execution delay in hh:mm format", so that
    // is the one format that absolutely has to work.
    EXPECT_EQ(ParseAlarmDuration("01:30"), 1h + 30min);
    EXPECT_EQ(ParseAlarmDuration("1:30"), 1h + 30min);
    EXPECT_EQ(ParseAlarmDuration("00:05"), 5min);
    EXPECT_EQ(ParseAlarmDuration("02:15:30"), 2h + 15min + 30s);
}

TEST(AlarmDurationTest, TheAcceptedDurationFormatsParseToTheSameSeconds)
{
    EXPECT_EQ(ParseAlarmDuration("1h30m15s"), 1h + 30min + 15s);
    EXPECT_EQ(ParseAlarmDuration("2h5m"), 2h + 5min);
    EXPECT_EQ(ParseAlarmDuration("45m30s"), 45min + 30s);
    EXPECT_EQ(ParseAlarmDuration("3 hours"), 3h);
    EXPECT_EQ(ParseAlarmDuration("3hour"), 3h);
    EXPECT_EQ(ParseAlarmDuration("20 min"), 20min);
    EXPECT_EQ(ParseAlarmDuration("20 minutes"), 20min);
    EXPECT_EQ(ParseAlarmDuration("90 sec"), 90s);
    EXPECT_EQ(ParseAlarmDuration("90 seconds"), 90s);
}

TEST(AlarmDurationTest, ASingleUnitOnItsOwnIsAccepted)
{
    EXPECT_EQ(ParseAlarmDuration("2h"), 2h);
    EXPECT_EQ(ParseAlarmDuration("30m"), 30min);
    EXPECT_EQ(ParseAlarmDuration("90s"), 90s);
    EXPECT_EQ(ParseAlarmDuration("2H"), 2h);
}

TEST(AlarmDurationTest, ZeroAndUnrecognisedDurationsBothComeBackAsZero)
{
    // An unparseable answer must not arm an alarm that never fires, so it has
    // to land on zero and expire on the next tick instead.
    for(const char* input : { "", "soon", "later today", "1", "1 fortnight", "h m s" })
        EXPECT_EQ(ParseAlarmDuration(input), 0s) << "'" << input << "' was not zero";

    EXPECT_EQ(ParseAlarmDuration("0h0m0s"), 0s);
}

TEST(AlarmDurationTest, TheLongestMatchingFormatWins)
{
    // "1h30m15s" must not be read as the shorter "1h30m", and a bare unit must
    // not swallow a compound one.
    EXPECT_NE(ParseAlarmDuration("1h30m15s"), 1h + 30min);
    EXPECT_EQ(ParseAlarmDuration("0h0m59s"), 59s);
}

/* --- Loading --- */

TEST_F(AlarmTest, EveryLoadedAlarmIsAnnouncedSoItsKeyCanBeRegistered)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1", "CMD[echo tea]");
    loader.Add("Standup", AlarmTrigger::Gui, "CTRL+F2", "CMD[echo standup]");
    MakeHandler();

    ASSERT_EQ(AlarmCount(), 2u);
    ASSERT_EQ(sink.loaded.size(), 2u) << "the application was not told about the alarm keys";
    EXPECT_EQ(sink.loaded[0].name, "Tea");
    EXPECT_EQ(sink.loaded[0].trigger_key, "CTRL+F1");
    EXPECT_EQ(sink.loaded[0].execute, "CMD[echo tea]");
    EXPECT_EQ(sink.loaded[1].trigger_key, "CTRL+F2");
}

TEST_F(AlarmTest, LoadingReplacesTheAlarmsRatherThanAppendingToThem)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();
    ASSERT_EQ(AlarmCount(), 1u);

    ASSERT_TRUE(handler->Load());
    EXPECT_EQ(AlarmCount(), 1u) << "a second load doubled the alarm list";
}

TEST_F(AlarmTest, AFailedLoadReportsFailureAndAnnouncesNothing)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    loader.fail_load = true;
    handler = std::make_unique<AlarmEntryHandler>(loader, &prompt, &sink);

    EXPECT_FALSE(handler->Load());
    EXPECT_TRUE(sink.loaded.empty()) << "a failed load must not register any keys";
}

TEST_F(AlarmTest, AnEmptyPathFallsBackToTheDefaultAlarmsFile)
{
    MakeHandler();
    std::filesystem::path path;

    EXPECT_TRUE(handler->LoadAlarms(path));
    EXPECT_EQ(path, handler->default_alarms);

    path.clear();
    EXPECT_TRUE(handler->SaveAlarms(path));
    EXPECT_EQ(path, handler->default_alarms);
    EXPECT_EQ(loader.last_saved_path, handler->default_alarms);
}

/* --- Arming --- */

TEST_F(AlarmTest, ArmingFromTheGuiAsksForADurationAndReportsIt)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "2m30s";
    handler->SetupAlarm(Alarm(0));

    EXPECT_EQ(prompt.call_count, 1);
    EXPECT_TRUE(prompt.last_pump_timer_once)
        << "arming from the GUI is outside the dialog timer, so it has to be pumped";
    EXPECT_TRUE(Alarm(0)->is_armed);
    EXPECT_EQ(Alarm(0)->duration, 2min + 30s);
    ASSERT_EQ(sink.armed.size(), 1u);
    EXPECT_EQ(sink.armed[0], (RecordingAlarmSink::Armed{ "Tea", 2min + 30s }));
}

TEST_F(AlarmTest, ArmingByIndexRefusesAnIndexThatDoesNotExist)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    handler->SetupAlarm(static_cast<std::uint8_t>(7));

    EXPECT_EQ(prompt.call_count, 0) << "no dialog should be shown for an alarm that is not there";
    EXPECT_TRUE(sink.armed.empty());
    EXPECT_FALSE(Alarm(0)->is_armed);
}

TEST_F(AlarmTest, AKeyPressArmsTheAlarmBoundToThatKeyAndOnlyThatOne)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    loader.Add("Standup", AlarmTrigger::Macro, "CTRL+F2");
    MakeHandler();

    prompt.answer = "10 min";
    handler->HandleKeypress("CTRL+F2");

    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_TRUE(Alarm(1)->is_armed);
    EXPECT_EQ(Alarm(1)->duration, 10min);
    ASSERT_EQ(sink.armed.size(), 1u);
    EXPECT_EQ(sink.armed[0].name, "Standup");
}

TEST_F(AlarmTest, AKeyNoAlarmIsBoundToShowsNoDialogAtAll)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    handler->HandleKeypress("CTRL+F9");

    EXPECT_EQ(prompt.call_count, 0) << "an unbound key must not pop the duration dialog";
    EXPECT_TRUE(sink.armed.empty());
}

TEST_F(AlarmTest, TheTrayIconPathAsksThePromptToPumpItsOwnTimer)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    handler->HandleKeypress("CTRL+F1", /*force_timer_call=*/false);
    EXPECT_FALSE(prompt.last_pump_timer_once);

    handler->HandleKeypress("CTRL+F1", /*force_timer_call=*/true);
    EXPECT_TRUE(prompt.last_pump_timer_once);
}

TEST_F(AlarmTest, AnUnparseableDurationStillArmsTheAlarmSoItExpiresImmediately)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "whenever";
    handler->SetupAlarm(Alarm(0));

    EXPECT_TRUE(Alarm(0)->is_armed);
    EXPECT_EQ(Alarm(0)->duration, 0s);

    handler->Tick();
    EXPECT_FALSE(Alarm(0)->is_armed) << "a zero duration has to expire on the first tick";
    EXPECT_EQ(sink.macro_requests, (std::vector<std::string>{ "CTRL+F1" }));
}

TEST_F(AlarmTest, CancellingDisarmsTheAlarmAndZeroesItsRemainingTime)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "1h";
    handler->SetupAlarm(Alarm(0));
    ASSERT_TRUE(Alarm(0)->is_armed);

    handler->CancelAlarm(Alarm(0));

    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_EQ(Alarm(0)->duration, 0s);

    handler->Tick();
    EXPECT_TRUE(sink.triggered.empty()) << "a cancelled alarm must never fire";
    EXPECT_EQ(Alarm(0)->duration, 0s) << "a cancelled alarm must not keep counting";
}

/* --- The countdown --- */

TEST_F(AlarmTest, AnArmedAlarmCountsDownOneSecondPerTickAndFiresAtZero)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "0h0m3s";
    handler->SetupAlarm(Alarm(0));

    handler->Tick();
    EXPECT_EQ(Alarm(0)->duration, 2s);
    EXPECT_TRUE(Alarm(0)->is_armed);
    handler->Tick();
    EXPECT_EQ(Alarm(0)->duration, 1s);
    EXPECT_TRUE(sink.triggered.empty()) << "the alarm fired a second early";

    handler->Tick();
    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_EQ(sink.triggered, (std::vector<std::string>{ "Tea" }));
    EXPECT_EQ(sink.macro_requests, (std::vector<std::string>{ "CTRL+F1" }));
}

TEST_F(AlarmTest, AMacroAlarmFiresItsKeyWhileAGuiAlarmJustDisarms)
{
    // The distinction is the whole point of the Trigger field: a macro alarm
    // presses its key, a GUI alarm only stops counting.
    loader.Add("Macro alarm", AlarmTrigger::Macro, "CTRL+F1");
    loader.Add("Gui alarm", AlarmTrigger::Gui, "CTRL+F2");
    MakeHandler();

    prompt.answer = "0h0m1s";
    handler->SetupAlarm(Alarm(0));
    handler->SetupAlarm(Alarm(1));

    handler->Tick();

    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_FALSE(Alarm(1)->is_armed);
    EXPECT_EQ(sink.macro_requests, (std::vector<std::string>{ "CTRL+F1" }));
    EXPECT_EQ(sink.triggered, (std::vector<std::string>{ "Macro alarm" }))
        << "a GUI alarm must not raise a triggered notification";
}

TEST_F(AlarmTest, ASinkMayCallBackIntoTheHandlerWhileItIsBeingNotified)
{
    // The macro sink does exactly this in the application: OnAlarmMacroRequested
    // runs the macro, and the macro engine arms alarms through HandleKeypress.
    // Notifying under the handler's own lock made that a deadlock, and made the
    // macro engine's lock and this one closable against each other.
    class ReentrantSink final : public IAlarmEventSink
    {
    public:
        AlarmEntryHandler* handler = nullptr;
        bool cancelled_from_callback = false;

        void OnAlarmLoaded(const AlarmEntry&) override {}
        void OnAlarmArmed(const std::string&, std::chrono::seconds) override {}
        void OnAlarmTriggered(const std::string&) override {}

        void OnAlarmMacroRequested(const std::string&) override
        {
            /* Any handler call that takes the lock will do; cancelling is the
               cheapest one that does not need a prompt. */
            /* The pointer comes out under the lock; CancelAlarm takes the
               same lock, so it runs outside WithModel. */
            AlarmEntry* first = handler->WithModel([](AlarmEntryHandler::Model& model)
            {
                return model.entries.front().get();
            });
            handler->CancelAlarm(first);
            cancelled_from_callback = true;
        }
    };

    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    ReentrantSink reentrant;
    AlarmEntryHandler reentrant_handler(loader, &prompt, &reentrant);
    ASSERT_TRUE(reentrant_handler.Load());
    reentrant.handler = &reentrant_handler;

    prompt.answer = "0h0m1s";
    AlarmEntry* first_alarm = reentrant_handler.WithModel([](AlarmEntryHandler::Model& model)
    {
        return model.entries.front().get();
    });
    reentrant_handler.SetupAlarm(first_alarm);

    reentrant_handler.Tick();  /* hangs if the notification runs under the lock */

    EXPECT_TRUE(reentrant.cancelled_from_callback);
    EXPECT_FALSE(reentrant_handler.WithModel([](AlarmEntryHandler::Model& model)
    {
        return model.entries.front()->is_armed;
    }));
}

TEST_F(AlarmTest, AnAlarmThatWasNeverArmedIsLeftAlone)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    for(int tick = 0; tick < 5; ++tick)
        handler->Tick();

    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_EQ(Alarm(0)->duration, 0s) << "an idle alarm must not count into the negative";
    EXPECT_TRUE(sink.triggered.empty());
}

TEST_F(AlarmTest, AnAlarmFiresOnceAndThenStaysQuiet)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "0h0m1s";
    handler->SetupAlarm(Alarm(0));

    for(int tick = 0; tick < 10; ++tick)
        handler->Tick();

    EXPECT_EQ(sink.triggered.size(), 1u) << "the alarm fired more than once";
    EXPECT_EQ(sink.macro_requests.size(), 1u);
}

TEST_F(AlarmTest, SeveralAlarmsCountDownIndependently)
{
    loader.Add("First", AlarmTrigger::Macro, "CTRL+F1");
    loader.Add("Second", AlarmTrigger::Macro, "CTRL+F2");
    MakeHandler();

    prompt.answer = "0h0m1s";
    handler->SetupAlarm(Alarm(0));
    prompt.answer = "0h0m3s";
    handler->SetupAlarm(Alarm(1));

    handler->Tick();
    EXPECT_EQ(sink.triggered, (std::vector<std::string>{ "First" }));
    EXPECT_TRUE(Alarm(1)->is_armed);
    EXPECT_EQ(Alarm(1)->duration, 2s);

    handler->Tick();
    handler->Tick();
    EXPECT_EQ(sink.triggered, (std::vector<std::string>{ "First", "Second" }));
}

TEST_F(AlarmTest, ReArmingAnAlarmReplacesTheTimeItHasLeft)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();

    prompt.answer = "1h";
    handler->SetupAlarm(Alarm(0));
    handler->Tick();
    ASSERT_EQ(Alarm(0)->duration, 1h - 1s);

    prompt.answer = "0h0m2s";
    handler->SetupAlarm(Alarm(0));
    EXPECT_EQ(Alarm(0)->duration, 2s) << "re-arming must not add to the old duration";
    ASSERT_EQ(sink.armed.size(), 2u);
    EXPECT_EQ(sink.armed[1].duration, 2s);
}

/* --- Working without the collaborators --- */

TEST_F(AlarmTest, AHandlerWithoutAPromptNeverArmsAnythingButStaysUsable)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    handler = std::make_unique<AlarmEntryHandler>(loader, nullptr, &sink);
    ASSERT_TRUE(handler->Load());

    handler->HandleKeypress("CTRL+F1");
    handler->SetupAlarm(Alarm(0));
    handler->Tick();

    EXPECT_FALSE(Alarm(0)->is_armed);
    EXPECT_TRUE(sink.armed.empty());
}

TEST_F(AlarmTest, AHandlerWithoutAnEventSinkStillCountsDown)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    handler = std::make_unique<AlarmEntryHandler>(loader, &prompt, nullptr);
    ASSERT_TRUE(handler->Load());

    prompt.answer = "0h0m2s";
    handler->SetupAlarm(Alarm(0));
    handler->Tick();
    EXPECT_EQ(Alarm(0)->duration, 1s);
    handler->Tick();
    EXPECT_FALSE(Alarm(0)->is_armed);
}

/* --- The XML loader --- */

namespace
{
constexpr const char* TWO_ALARMS_XML = R"(<AlarmsXml>
	<Alarm>
		<Name>Tea</Name>
		<Trigger>macro</Trigger>
		<Key>CTRL+F1</Key>
		<Execute>CMD[echo tea]</Execute>
		<ShowDialog>true</ShowDialog>
	</Alarm>
	<Alarm>
		<Name>Standup</Name>
		<Trigger>gui</Trigger>
		<Key>CTRL+F2</Key>
		<Execute>CMD[echo standup]</Execute>
		<ShowDialog>false</ShowDialog>
	</Alarm>
</AlarmsXml>)";
}

TEST(AlarmXmlTest, AnAlarmFileIsReadIntoEntries)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("Alarms.xml");
    WriteFile(path, TWO_ALARMS_XML);

    XmlAlarmEntryLoader loader;
    std::vector<std::unique_ptr<AlarmEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0]->name, "Tea");
    EXPECT_EQ(entries[0]->trigger, AlarmTrigger::Macro);
    EXPECT_EQ(entries[0]->trigger_key, "CTRL+F1");
    EXPECT_EQ(entries[0]->execute, "CMD[echo tea]");
    EXPECT_TRUE(entries[0]->show_dialog);
    EXPECT_EQ(entries[1]->trigger, AlarmTrigger::Gui);
    EXPECT_FALSE(entries[1]->show_dialog);

    // Nothing is armed by loading.
    EXPECT_FALSE(entries[0]->is_armed);
    EXPECT_EQ(entries[0]->duration, 0s);
}

TEST(AlarmXmlTest, AlarmsSurviveASaveAndLoadRoundTrip)
{
    ScopedTempDirectory temp;
    const auto source = temp.File("Alarms.xml");
    const auto destination = temp.File("Alarms-copy.xml");
    WriteFile(source, TWO_ALARMS_XML);

    XmlAlarmEntryLoader loader;
    std::vector<std::unique_ptr<AlarmEntry>> entries;
    ASSERT_TRUE(loader.Load(source, entries));
    ASSERT_TRUE(loader.Save(destination, entries));

    std::vector<std::unique_ptr<AlarmEntry>> reloaded;
    ASSERT_TRUE(loader.Load(destination, reloaded));

    ASSERT_EQ(reloaded.size(), entries.size());
    for(std::size_t index = 0; index < entries.size(); ++index)
    {
        EXPECT_EQ(reloaded[index]->name, entries[index]->name);
        EXPECT_EQ(reloaded[index]->trigger, entries[index]->trigger);
        EXPECT_EQ(reloaded[index]->trigger_key, entries[index]->trigger_key);
        EXPECT_EQ(reloaded[index]->execute, entries[index]->execute);
        EXPECT_EQ(reloaded[index]->show_dialog, entries[index]->show_dialog);
    }
}

TEST(AlarmXmlTest, ADuplicateAlarmNameIsSkippedRatherThanAdded)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("Alarms.xml");
    WriteFile(path, R"(<AlarmsXml>
	<Alarm>
		<Name>Tea</Name>
		<Trigger>macro</Trigger>
		<Key>CTRL+F1</Key>
		<Execute>CMD[echo one]</Execute>
		<ShowDialog>true</ShowDialog>
	</Alarm>
	<Alarm>
		<Name>Tea</Name>
		<Trigger>macro</Trigger>
		<Key>CTRL+F2</Key>
		<Execute>CMD[echo two]</Execute>
		<ShowDialog>true</ShowDialog>
	</Alarm>
</AlarmsXml>)");

    XmlAlarmEntryLoader loader;
    std::vector<std::unique_ptr<AlarmEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0]->execute, "CMD[echo one]") << "the first definition wins";
}

TEST(AlarmXmlTest, AnUnknownTriggerNameLoadsAsInvalidAndNeverFires)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("Alarms.xml");
    WriteFile(path, R"(<AlarmsXml>
	<Alarm>
		<Name>Broken</Name>
		<Trigger>whistle</Trigger>
		<Key>CTRL+F1</Key>
		<Execute>CMD[echo hi]</Execute>
		<ShowDialog>true</ShowDialog>
	</Alarm>
</AlarmsXml>)");

    XmlAlarmEntryLoader loader;
    std::vector<std::unique_ptr<AlarmEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0]->trigger, AlarmTrigger::Invalid);

    RecordingAlarmSink sink;
    struct PassThroughLoader final : public IAlarmEntryLoader
    {
        explicit PassThroughLoader(std::vector<std::unique_ptr<AlarmEntry>>& source) : m_source(source) {}
        bool Load(const std::filesystem::path&, std::vector<std::unique_ptr<AlarmEntry>>& e) override
        {
            e = std::move(m_source);
            return true;
        }
        bool Save(const std::filesystem::path&, std::vector<std::unique_ptr<AlarmEntry>>&) const override
        {
            return true;
        }
        std::vector<std::unique_ptr<AlarmEntry>>& m_source;
    } pass_through(entries);

    ScriptedPrompt prompt;
    prompt.answer = "0h0m1s";
    AlarmEntryHandler handler(pass_through, &prompt, &sink);
    ASSERT_TRUE(handler.Load());
    AlarmEntry* alarm = handler.WithModel([](AlarmEntryHandler::Model& model)
    {
        return model.entries[0].get();
    });
    handler.SetupAlarm(alarm);
    handler.Tick();

    EXPECT_FALSE(handler.WithModel([](AlarmEntryHandler::Model& model)
    {
        return model.entries[0]->is_armed;
    }));
    EXPECT_TRUE(sink.macro_requests.empty()) << "an invalid trigger must not press a key";
    EXPECT_TRUE(sink.triggered.empty());
}

TEST(AlarmXmlTest, AMalformedOrMissingFileFailsInsteadOfThrowing)
{
    ScopedTempDirectory temp;
    XmlAlarmEntryLoader loader;

    std::vector<std::unique_ptr<AlarmEntry>> entries;
    EXPECT_FALSE(loader.Load(temp.File("does-not-exist.xml"), entries));
    EXPECT_TRUE(entries.empty());

    const auto truncated = temp.File("truncated.xml");
    WriteFile(truncated, "<AlarmsXml><Alarm><Name>Tea");
    EXPECT_FALSE(loader.Load(truncated, entries));

    const auto incomplete = temp.File("incomplete.xml");
    WriteFile(incomplete, "<AlarmsXml><Alarm><Name>Tea</Name></Alarm></AlarmsXml>");
    EXPECT_FALSE(loader.Load(incomplete, entries)) << "a missing Trigger element must be reported";
}

TEST(AlarmXmlTest, TheAlarmsFileThisProjectShipsIsUnderstoodByTheLoader)
{
    // Alarms.xml in the repository root is what a new user starts from, and
    // the loader silently drops an alarm whose elements it cannot find.
    const auto path = std::filesystem::path(WINDOWSHELPER_SOURCE_DIR) / "Alarms.xml";

    XmlAlarmEntryLoader loader;
    std::vector<std::unique_ptr<AlarmEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries)) << path.generic_string();
    ASSERT_FALSE(entries.empty()) << "the shipped example defines no usable alarm";

    for(const auto& entry : entries)
    {
        EXPECT_NE(entry->trigger, AlarmTrigger::Invalid)
            << "alarm '" << entry->name << "' has a trigger the loader does not know";
        EXPECT_FALSE(entry->trigger_key.empty());
        EXPECT_FALSE(entry->execute.empty());
    }
}

/* --- The worker thread --- */

TEST_F(AlarmTest, InitLoadsTheAlarmsAndStartsTheCountdownWorker)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    handler = std::make_unique<AlarmEntryHandler>(loader, &prompt, &sink);
    handler->Init();

    ASSERT_EQ(AlarmCount(), 1u);
    EXPECT_EQ(loader.load_count, 1);

    // One tick per second, so a one second alarm is gone well inside five.
    prompt.answer = "0h0m1s";
    handler->SetupAlarm(Alarm(0));

    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while(Alarm(0)->is_armed && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(20ms);

    EXPECT_FALSE(Alarm(0)->is_armed) << "the worker thread never counted the alarm down";
    EXPECT_EQ(sink.triggered, (std::vector<std::string>{ "Tea" }));
}

TEST_F(AlarmTest, AHandlerThatWasNeverInitialisedShutsDownWithoutHanging)
{
    loader.Add("Tea", AlarmTrigger::Macro, "CTRL+F1");
    MakeHandler();
    handler.reset();
    SUCCEED() << "destroying a handler with no worker must not block";
}
