#include "pch.hpp"

#include "CustomMacro.hpp"
#include "ScriptLauncher.hpp"
#include "SettingsReader.hpp"
#include "interface/ICommandRunner.hpp"
#include "interface/IFileSystem.hpp"
#include "interface/IScriptCommandResolver.hpp"

#include <gtest/gtest.h>
#include <boost/property_tree/ini_parser.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <algorithm>
#include <optional>
#include <vector>

/* The macro keyword help in settings.ini is generated from macro_keywords::kAll,
   the same table the parser matches against. It used to be sixteen hand-written
   comment lines restating the table, with nothing checking the two agreed. */

namespace
{
/* MacroSettings writes the ScriptLauncher's key alongside the macro block, so
   a launcher has to exist. It is never asked to launch anything here, and each
   of its three collaborators has exactly one method. */
class NoRunner final : public ICommandRunner
{
public:
    [[nodiscard]] bool Start(std::string_view, bool) override { return false; }
};

class NoFileSystem final : public IFileSystem
{
public:
    [[nodiscard]] bool Exists(const std::filesystem::path&) const noexcept override { return false; }
};

class NoResolver final : public IScriptCommandResolver
{
public:
    [[nodiscard]] std::optional<std::string> Resolve(const std::filesystem::path&) const override
    {
        return std::nullopt;
    }
};

// !\brief The "# ..." lines the macro block writes, without the leading marker.
[[nodiscard]] std::vector<std::string> WrittenHelpLines()
{
    CustomMacro macro;
    NoRunner runner;
    NoFileSystem file_system;
    NoResolver resolver;
    ScriptLauncher launcher(runner, file_system, resolver);
    MacroSettings settings(macro, launcher);

    std::ostringstream out;
    settings.SaveDefaultSettings(out);

    std::vector<std::string> lines;
    std::istringstream in(out.str());
    for(std::string line; std::getline(in, line);)
    {
        if(!line.empty() && line.back() == '\r')
            line.pop_back();
        if(line.starts_with("# "))
            lines.push_back(line.substr(2));
        else if(line == "#")
            lines.push_back({});
    }
    return lines;
}
}

TEST(MacroKeywordHelpTest, EveryKeywordInTheTableGetsAHelpLine)
{
    const auto written = WrittenHelpLines();

    for(const macro_keywords::Keyword& keyword : macro_keywords::kAll)
    {
        ASSERT_FALSE(keyword.help.empty())
            << keyword.token << " has no help line, so a user reading settings.ini "
            << "would not learn the keyword exists";
        EXPECT_NE(std::ranges::find(written, std::string(keyword.help)), written.end())
            << "the help for " << keyword.token << " was not written";
        if(!keyword.help_alternate.empty())
        {
            EXPECT_NE(std::ranges::find(written, std::string(keyword.help_alternate)),
                written.end()) << "the second form of " << keyword.token << " was not written";
        }
    }
}

TEST(MacroKeywordHelpTest, EveryHelpLineStartsWithItsOwnToken)
{
    /* The line a user reads and the token the parser matches are the same
       string in the same row, so they cannot drift apart - this checks the row
       is self-consistent. */
    for(const macro_keywords::Keyword& keyword : macro_keywords::kAll)
    {
        EXPECT_TRUE(keyword.help.starts_with(keyword.token))
            << keyword.token << " has help that describes something else: " << keyword.help;
        if(!keyword.help_alternate.empty())
        {
            EXPECT_TRUE(keyword.help_alternate.starts_with(keyword.token))
                << keyword.token << " has an alternate form describing something else";
        }
    }
}

TEST(MacroEditorTest, SavesAndReloadsOnlyTheSelectedProfileAndRejectsAnInvalidEdit)
{
    struct TempConfig
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() / "windowshelper-macro-editor-test.ini";
        ~TempConfig()
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } config;
    const std::string original =
        "[Keys_Global]\nG1 = BIND_NAME[Existing] DELAY[10]\n"
        "[Keys_Macro1]\nAppName = Notepad\nG2 = DELAY[20]\n"
        "[App]\n# keep me\nRememberWindowSize = 1\n";
    {
        std::ofstream out(config.path, std::ios::binary);
        out << original;
        ASSERT_TRUE(out.good());
    }

    CustomMacro macro;
    NoRunner runner;
    NoFileSystem file_system;
    NoResolver resolver;
    ScriptLauncher launcher(runner, file_system, resolver);
    MacroSettings settings(macro, launcher);
    const auto reload = [&]
    {
        boost::property_tree::ptree tree;
        boost::property_tree::read_ini(config.path.string(), tree);
        SettingsReader reader(tree);
        settings.LoadSettings(reader);
    };
    const auto contents = [&]
    {
        std::ifstream in(config.path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    reload();
    ASSERT_EQ(settings.ProfileNames(), (std::vector<std::string>{ "Global", "Notepad" }));
    std::string error;
    MacroBindingEdit edit{ "Editor test", {{ 3, "80-10" }} };
    EXPECT_FALSE(settings.SaveBinding(1, "G1", edit, error, config.path));
    EXPECT_EQ(contents(), original);
    EXPECT_TRUE(settings.Binding(1, "G1").actions.empty());

    edit.actions = {{ 1, "text with # and [bracket" }, { 3, "5-20" }};
    ASSERT_TRUE(settings.SaveBinding(1, "G1", edit, error, config.path)) << error;
    const auto live = settings.Binding(1, "G1");
    ASSERT_EQ(live.actions.size(), 2u);
    EXPECT_EQ(live.actions.front().argument, edit.actions.front().argument);
    EXPECT_EQ(live.actions.back().argument, edit.actions.back().argument);
    EXPECT_EQ(settings.Binding(0, "G1").name, "Existing");
    reload();
    EXPECT_EQ(settings.Binding(1, "G1").name, "Editor test");
    EXPECT_EQ(settings.Binding(1, "G1").actions.size(), 2u);

    ASSERT_TRUE(settings.SaveBinding(1, "G1", {}, error, config.path)) << error;
    EXPECT_EQ(contents(), original);
    EXPECT_TRUE(settings.Binding(1, "G1").actions.empty());
}

TEST(MacroKeywordHelpTest, TheGeneratedBlockMatchesTheShippedExampleFile)
{
    /* settings.example.ini is shipped, and this block is what a user reads to
       learn the macro language. Generating it must not have changed a byte. */
    std::filesystem::path root = std::filesystem::current_path();
    while(!root.empty() && !std::filesystem::exists(root / "settings.example.ini"))
    {
        if(!root.has_parent_path() || root.parent_path() == root)
            break;
        root = root.parent_path();
    }
    const auto example = root / "settings.example.ini";
    ASSERT_TRUE(std::filesystem::exists(example))
        << "settings.example.ini not found from " << std::filesystem::current_path().string();

    std::vector<std::string> shipped;
    {
        std::ifstream in(example);
        bool collecting = false;
        for(std::string line; std::getline(in, line);)
        {
            if(!line.empty() && line.back() == '\r')
                line.pop_back();
            if(line.starts_with("# Possible macro keywords"))
            {
                collecting = true;
                continue;
            }
            if(!collecting)
                continue;
            if(!line.starts_with("# "))
                break;
            shipped.push_back(line.substr(2));
        }
    }
    ASSERT_FALSE(shipped.empty()) << "the keyword block was not found in the example file";

    const auto written = WrittenHelpLines();
    const auto start = std::ranges::find(written, shipped.front());
    ASSERT_NE(start, written.end()) << "the generated block does not start where the shipped one does";

    const std::vector<std::string> generated(start, start + static_cast<std::ptrdiff_t>(
        std::min(shipped.size(), static_cast<std::size_t>(written.end() - start))));
    EXPECT_EQ(generated, shipped);
}
