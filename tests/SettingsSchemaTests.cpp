#include "TestFramework.hpp"

#include "SettingsSchema.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace
{
[[nodiscard]] std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if(!file)
        return {};
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

[[nodiscard]] std::filesystem::path RepositoryRoot()
{
#ifdef WINDOWSHELPER_SOURCE_DIR
    return std::filesystem::path(WINDOWSHELPER_SOURCE_DIR);
#else
    return std::filesystem::current_path();
#endif
}

[[nodiscard]] std::string Describe(const std::vector<settings_schema::SettingName>& names)
{
    std::string text;
    for(const auto& name : names)
    {
        if(!text.empty())
            text += ", ";
        text += "[";
        text += name.section;
        text += "] ";
        text += name.key;
    }
    return text;
}

}

/* --- The panel list --- */

TEST_CASE(UsedPagesRoundTripsForEveryCombinationOfPanels)
{
    // Names are matched as substrings, so a page name that contains another
    // one would quietly turn a single panel into two. Every combination has to
    // survive a write followed by a read.
    for(std::uint16_t bits = 0; bits <= settings_schema::Page_All; ++bits)
    {
        const std::string text = settings_schema::FormatUsedPages(bits);
        EXPECT_EQ(settings_schema::ParseUsedPages(text), bits);
    }
}

TEST_CASE(UsedPagesUnderstandsTheListTheShippedSettingsFileContains)
{
    const std::uint16_t pages = settings_schema::ParseUsedPages(
        "Main, StringEscaper, Debug, FileBrowser, CmdExecutor, TimeTracker, Backup, Log");

    EXPECT_EQ(pages, static_cast<std::uint16_t>(
        settings_schema::Page_Main | settings_schema::Page_StringEscaper |
        settings_schema::Page_Debug | settings_schema::Page_FileBrowser |
        settings_schema::Page_CmdExecutor | settings_schema::Page_TimeTracker |
        settings_schema::Page_Backup | settings_schema::Page_Log));
}

TEST_CASE(UsedPagesIgnoresCaseAndSeparators)
{
    EXPECT_EQ(settings_schema::ParseUsedPages("main,log"),
        settings_schema::ParseUsedPages("MAIN | LOG"));
    EXPECT_EQ(settings_schema::ParseUsedPages("Log Main"),
        settings_schema::ParseUsedPages("Main, Log"));
}

TEST_CASE(AnEmptyOrUnknownPageListSelectsNothing)
{
    EXPECT_EQ(settings_schema::ParseUsedPages(""), 0);
    EXPECT_EQ(settings_schema::ParseUsedPages("Nonsense, Whatever"), 0);
    EXPECT_EQ(settings_schema::FormatUsedPages(settings_schema::ParseUsedPages("")), std::string{});
}

TEST_CASE(FormattingSeparatesPanelsWithACommaAndNoTrailingOne)
{
    EXPECT_EQ(settings_schema::FormatUsedPages(settings_schema::Page_Main | settings_schema::Page_Log),
        std::string("Main, Log"));
    EXPECT_EQ(settings_schema::FormatUsedPages(settings_schema::Page_Did), std::string("Did"));
    EXPECT_EQ(settings_schema::FormatUsedPages(0), std::string{});
}

/* --- Reading section and key names out of an ini file --- */

TEST_CASE(SettingNamesAreReadFromEverySectionIncludingTheMacroOnes)
{
    const auto names = settings_schema::ReadSettingNames(
        "[App]\n"
        "MinimizeOnExit = 0\n"
        "\n"
        "# a comment\n"
        "; another one\n"
        "[Keys_Global]\n"
        "NUM_0 = BIND_NAME[x] KEY_SEQ[A+B]\n"
        "[Backup_1]\n"
        "From = C:\\somewhere\n");

    ASSERT_EQ(names.size(), static_cast<std::size_t>(3));
    EXPECT_EQ(names[0].first, std::string("App"));
    EXPECT_EQ(names[0].second, std::string("MinimizeOnExit"));
    EXPECT_EQ(names[1].first, std::string("Keys_Global"));
    EXPECT_EQ(names[1].second, std::string("NUM_0"));
    EXPECT_EQ(names[2].first, std::string("Backup_1"));
    EXPECT_EQ(names[2].second, std::string("From"));
}

TEST_CASE(AKeyOutsideAnySectionOrWithoutAValueIsIgnored)
{
    const auto names = settings_schema::ReadSettingNames(
        "Orphan = 1\n"
        "[App]\n"
        "NotASetting\n"
        "= 5\n"
        "Real = 7\n");

    ASSERT_EQ(names.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(names[0].second, std::string("Real"));
}

TEST_CASE(BothLineEndingsAndAMissingFinalNewlineAreHandled)
{
    const auto crlf = settings_schema::ReadSettingNames("[App]\r\nDefaultPage = 1\r\n");
    ASSERT_EQ(crlf.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(crlf[0].second, std::string("DefaultPage"));

    const auto no_newline = settings_schema::ReadSettingNames("[App]\nDefaultPage = 1");
    ASSERT_EQ(no_newline.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(no_newline[0].second, std::string("DefaultPage"));

    EXPECT_TRUE(settings_schema::ReadSettingNames("").empty());
}

/* --- The schema itself --- */

TEST_CASE(TheSchemaDeclaresEverySettingItLists)
{
    for(const auto& setting : settings_schema::RequiredSettings())
        EXPECT_TRUE(settings_schema::IsDeclared(setting.section, setting.key));
    for(const auto& setting : settings_schema::ConditionalSettings())
        EXPECT_TRUE(settings_schema::IsDeclared(setting.section, setting.key));

    EXPECT_FALSE(settings_schema::IsDeclared("App", "NoSuchSetting"));
    EXPECT_FALSE(settings_schema::IsDeclared("NoSuchSection", "Enable"));
}

TEST_CASE(NumberedSectionsMatchTheirFamily)
{
    // Backup_1, Backup_2 and so on all use the same keys, and so do the
    // per-application macro sections.
    EXPECT_TRUE(settings_schema::IsDeclared("Backup_1", "From"));
    EXPECT_TRUE(settings_schema::IsDeclared("Backup_17", "MaxBackups"));
    EXPECT_FALSE(settings_schema::IsDeclared("Backup_", "NoSuchKey"));
    EXPECT_FALSE(settings_schema::IsDeclared("Backup_one", "From"));
}

TEST_CASE(NoSettingIsListedTwiceOrInBothTables)
{
    std::set<std::pair<std::string, std::string>> seen;
    for(const auto* table : { &settings_schema::RequiredSettings(), &settings_schema::ConditionalSettings() })
    {
        for(const auto& setting : *table)
        {
            const auto entry = std::make_pair(std::string(setting.section), std::string(setting.key));
            EXPECT_TRUE(seen.insert(entry).second);
        }
    }
}

TEST_CASE(AMissingRequiredSettingIsReported)
{
    const auto missing = settings_schema::MissingRequiredSettings(
        "[App]\n"
        "MinimizeOnExit = 0\n");

    EXPECT_FALSE(missing.empty());

    const bool minimize_on_exit_reported = std::ranges::any_of(missing,
        [](const settings_schema::SettingName& name)
        {
            return name.section == "App" && name.key == "MinimizeOnExit";
        });
    EXPECT_FALSE(minimize_on_exit_reported);

    const bool default_page_reported = std::ranges::any_of(missing,
        [](const settings_schema::SettingName& name)
        {
            return name.section == "App" && name.key == "DefaultPage";
        });
    EXPECT_TRUE(default_page_reported);
}

/* --- The settings.ini this project ships --- */

TEST_CASE(TheExampleSettingsFileDefinesEveryRequiredSetting)
{
    // Settings::LoadFile stops at the first required setting it cannot find and
    // leaves everything after it at its default, so an example file that is one
    // renamed key out of date silently disables half the application.
    const auto path = RepositoryRoot() / "settings.example.ini";
    const std::string content = ReadFile(path);
    ASSERT_TRUE(!content.empty());

    const auto missing = settings_schema::MissingRequiredSettings(content);
    if(!missing.empty())
        test_framework::ReportFailure(__FILE__, __LINE__, Describe(missing).c_str());
}

TEST_CASE(TheExampleSettingsFileDefinesTheConditionalSettingsToo)
{
    // These do not stop a load when absent, but the example is what a new user
    // copies, so it should show every setting that exists.
    const auto path = RepositoryRoot() / "settings.example.ini";
    const std::string content = ReadFile(path);
    ASSERT_TRUE(!content.empty());

    const auto defined = settings_schema::ReadSettingNames(content);
    for(const auto& setting : settings_schema::ConditionalSettings())
    {
        const bool present = std::ranges::any_of(defined, [&](const auto& entry)
        {
            if(entry.second != setting.key)
                return false;
            return entry.first == setting.section || entry.first.starts_with(setting.section);
        });

        if(!present && setting.key != "Device")  /* [ModbusMaster] Device is opt-in */
        {
            const std::string message = "[" + std::string(setting.section) + "] " +
                std::string(setting.key) + " is missing from settings.example.ini";
            test_framework::ReportFailure(__FILE__, __LINE__, message.c_str());
        }
    }
}

TEST_CASE(EverySettingTheExampleFileDefinesIsKnownToTheSchema)
{
    // The other direction: a setting that was removed from the loader but left
    // in the example file is dead weight a user will try to change.
    const auto path = RepositoryRoot() / "settings.example.ini";
    const std::string content = ReadFile(path);
    ASSERT_TRUE(!content.empty());

    for(const auto& [section, key] : settings_schema::ReadSettingNames(content))
    {
        /* Macro sections hold arbitrary user-chosen key names, and the AppName
           entry that labels a per-application profile. */
        if(section == "Keys_Global" || section.starts_with("Keys_Macro"))
            continue;

        if(!settings_schema::IsDeclared(section, key))
        {
            const std::string message = "[" + section + "] " + key +
                " is in settings.example.ini but nothing reads it";
            test_framework::ReportFailure(__FILE__, __LINE__, message.c_str());
        }
    }
}

TEST_CASE(TheExampleSettingsFilePanelListIsUnderstood)
{
    const auto path = RepositoryRoot() / "settings.example.ini";
    const std::string content = ReadFile(path);
    ASSERT_TRUE(!content.empty());

    const auto names = settings_schema::ReadSettingNames(content);
    const auto used_pages = std::ranges::find_if(names, [](const auto& entry)
    {
        return entry.first == "App" && entry.second == "UsedPages";
    });
    ASSERT_TRUE(used_pages != names.end());

    // Find the value the example gives, and check it names something real.
    const std::size_t line_begin = content.find("UsedPages");
    ASSERT_TRUE(line_begin != std::string::npos);
    const std::size_t equals = content.find('=', line_begin);
    ASSERT_TRUE(equals != std::string::npos);
    const std::size_t line_end = content.find_first_of("\r\n", equals);
    const std::string value = content.substr(equals + 1, line_end - equals - 1);

    EXPECT_TRUE(settings_schema::ParseUsedPages(value) != 0);
}
