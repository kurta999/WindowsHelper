#include "TestFramework.hpp"

#include "LogFileSearch.hpp"

#include <string>

/* Reading back what the logger wrote. The parser this replaced was a
   twelve-field sscanf over fixed char buffers, and the function field was
   255 wide - so any line whose signature was longer was skipped, silently,
   because a skipped line and a line that did not match look identical. */

namespace
{
// !\brief A log line in the layout LOG_FILE_FORMAT writes.
[[nodiscard]] std::string LineWith(const std::string& level, const std::string& file,
    const std::string& function, const std::string& message)
{
    return "2026.08.24 07:02:12.584 [" + level + "] [" + file + ":68 - " + function + "] " + message;
}
}

TEST_CASE(ALogLineSplitsIntoLevelFileFunctionAndMessage)
{
    const std::string line = LineWith("Error", "XmlDocument.cpp", "bool Load()", "Malformed file");
    const auto parsed = log_file::Parse(line);

    EXPECT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->level == "Error");
    EXPECT_TRUE(parsed->file == "XmlDocument.cpp");
    EXPECT_TRUE(parsed->function == "bool Load()");
    EXPECT_TRUE(parsed->message == "Malformed file");
}

TEST_CASE(AFunctionSignatureLongerThanTwoHundredFiftyFiveCharactersStillParses)
{
    /* This is the defect. MSVC writes decorated signatures, and the longest in
       a recent run of the test suite was 629 characters - twelve of sixty-five
       lines were over 255. The old parser returned 11 fields instead of 12 for
       each of them and the caller skipped the line. */
    const std::string long_function =
        "void __cdecl utils::xml::LoadEntries(const class std::filesystem::path &,"
        "class std::basic_string_view<char,struct std::char_traits<char> >,"
        "const class std::function<void __cdecl(struct std::pair<class std::basic_string<char,"
        "struct std::char_traits<char>,class std::allocator<char> > const ,"
        "class boost::property_tree::basic_ptree<class std::basic_string<char> > > const &)> &)";
    EXPECT_TRUE(long_function.length() > 255);

    /* Named, not a temporary: Parse returns views into the line it was given. */
    const std::string line = LineWith("Error", "XmlDocument.cpp", long_function, "Malformed");
    const auto parsed = log_file::Parse(line);

    EXPECT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->function == long_function);
    EXPECT_TRUE(parsed->message == "Malformed");
    EXPECT_TRUE(parsed->file == "XmlDocument.cpp");
}

TEST_CASE(AMessageLongerThanFiveHundredElevenCharactersIsNotTruncated)
{
    /* The message field was %511[^\n], so a filter matching text past that
       point could not find it. */
    const std::string message(900, 'x');
    const std::string line = LineWith("Warning", "a.cpp", "f()", message + "needle");
    const auto parsed = log_file::Parse(line);

    EXPECT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->message.length() == message.length() + 6);
    EXPECT_TRUE(log_file::ContainsIgnoringCase(parsed->message, "needle"));
}

TEST_CASE(AMessageContainingBracketsKeepsThemAll)
{
    const std::string line = LineWith("Normal", "a.cpp", "f()", "loaded [2] entries [ok]");
    const auto parsed = log_file::Parse(line);

    EXPECT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->message == "loaded [2] entries [ok]");
}

TEST_CASE(AContinuationOfAMultiLineMessageIsNotMistakenForARecord)
{
    /* A message with a newline in it puts a line into the file that is not a
       record. It does not start with a digit, which is what rules it out. */
    EXPECT_TRUE(!log_file::Parse("    continued [text] here] and more").has_value());
    EXPECT_TRUE(!log_file::Parse("").has_value());
}

TEST_CASE(ALineMissingTheLocationBracketsIsNotARecord)
{
    EXPECT_TRUE(!log_file::Parse("2026.08.24 07:02:12.584 [Error] no location here").has_value());
    EXPECT_TRUE(!log_file::Parse("2026.08.24 07:02:12.584 [Error] [NoColonOrDash] message").has_value());
}

TEST_CASE(FilteringIgnoresCaseAndAnEmptyFilterPassesEverything)
{
    const std::string line = LineWith("Warning", "a.cpp", "f()", "Duplicate offset for FrameID");
    const auto parsed = log_file::Parse(line);
    EXPECT_TRUE(parsed.has_value());

    EXPECT_TRUE(log_file::Matches(*parsed, "duplicate", "warning"));
    EXPECT_TRUE(log_file::Matches(*parsed, "DUPLICATE", "WARNING"));
    EXPECT_TRUE(log_file::Matches(*parsed, "", ""));
    EXPECT_TRUE(!log_file::Matches(*parsed, "duplicate", "error"));
    EXPECT_TRUE(!log_file::Matches(*parsed, "missing", "warning"));
}

TEST_CASE(TheLevelFilterMatchesTheLevelNotTheMessage)
{
    /* Both filters used to run over their own field, and they still do - a
       message that happens to contain "Error" is not an Error line. */
    const std::string line = LineWith("Normal", "a.cpp", "f()", "recovered from an Error earlier");
    const auto parsed = log_file::Parse(line);

    EXPECT_TRUE(parsed.has_value());
    EXPECT_TRUE(!log_file::Matches(*parsed, "", "Error"));
    EXPECT_TRUE(log_file::Matches(*parsed, "Error", ""));
}

TEST_CASE(ParsingIsUsableAtCompileTime)
{
    static_assert(log_file::Parse("2026.01.01 00:00:00.000 [Debug] [a.cpp:1 - f()] hi")->level == "Debug");
    static_assert(log_file::ContainsIgnoringCase("Warning", "warn"));
    static_assert(!log_file::ContainsIgnoringCase("Warning", "error"));
    EXPECT_TRUE(true);
}
