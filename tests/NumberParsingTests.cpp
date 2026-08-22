#include "TestFramework.hpp"

#include "utils/NumberParsing.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

using utils::ParseMode;

namespace
{
// The optional the assertion compares against has to be built at the target
// type: /W4 /WX rejects the int literal narrowing inside optional's constructor.
template <typename T>
constexpr std::optional<T> Some(T value)
{
    return std::optional<T>(value);
}
}

TEST_CASE(TryParseReadsAPlainNumber)
{
    EXPECT_EQ(utils::TryParse<uint32_t>("1234"), Some<uint32_t>(1234));
    EXPECT_EQ(utils::TryParse<int32_t>("-17"), Some<int32_t>(-17));
}

TEST_CASE(TryParseIgnoresSurroundingWhitespace)
{
    EXPECT_EQ(utils::TryParse<uint16_t>("  42\t"), Some<uint16_t>(42));
    EXPECT_EQ(utils::TryParse<uint16_t>("\r\n7 "), Some<uint16_t>(7));
}

TEST_CASE(TryParseRejectsTrailingInput)
{
    /* std::stoi turned "12G" into 12, so an operation ran against the wrong
       frame. Whole mode is what stops that being silent. */
    EXPECT_FALSE(utils::TryParse<uint32_t>("12G").has_value());
    EXPECT_FALSE(utils::TryParse<uint32_t>("5 apples").has_value());
    EXPECT_EQ(utils::TryParse<uint32_t>("12G", ParseMode::Prefix), Some<uint32_t>(12));
}

TEST_CASE(TryParseRejectsGarbageInsteadOfThrowing)
{
    EXPECT_FALSE(utils::TryParse<uint32_t>("").has_value());
    EXPECT_FALSE(utils::TryParse<uint32_t>("   ").has_value());
    EXPECT_FALSE(utils::TryParse<uint32_t>("abc").has_value());
    EXPECT_FALSE(utils::TryParse<uint32_t>("-1").has_value());
}

TEST_CASE(TryParseRangeChecksNarrowTargets)
{
    EXPECT_EQ(utils::TryParse<uint8_t>("255"), Some<uint8_t>(255));
    EXPECT_FALSE(utils::TryParse<uint8_t>("256").has_value());
    EXPECT_EQ(utils::TryParse<int8_t>("-128"), Some<int8_t>(-128));
    EXPECT_FALSE(utils::TryParse<int8_t>("-129").has_value());
}

TEST_CASE(TryParseDoesNotTruncateWideValues)
{
    EXPECT_EQ(utils::TryParse<uint64_t>("4294967296"), Some<uint64_t>(4294967296ULL));
    EXPECT_FALSE(utils::TryParse<uint32_t>("4294967296").has_value());
}

TEST_CASE(TryParseHandlesHexWithAnExplicitBase)
{
    EXPECT_EQ(utils::TryParse<uint32_t>("1AF", ParseMode::Whole, 16), Some<uint32_t>(0x1AF));
    EXPECT_FALSE(utils::TryParse<uint32_t>("1AG", ParseMode::Whole, 16).has_value());
}

TEST_CASE(TryParseReadsFloatingPoint)
{
    const auto value = utils::TryParse<double>("2.5");
    EXPECT_TRUE(value.has_value());
    EXPECT_TRUE(value.value_or(0.0) > 2.49 && value.value_or(0.0) < 2.51);
    EXPECT_FALSE(utils::TryParse<double>("2.5x").has_value());
}

TEST_CASE(ParseOrKeepsTheFallbackOnBadInput)
{
    EXPECT_EQ(utils::ParseOr<uint8_t>("9", 3), static_cast<uint8_t>(9));
    EXPECT_EQ(utils::ParseOr<uint8_t>("nope", 3), static_cast<uint8_t>(3));
    EXPECT_EQ(utils::ParseOr<uint8_t>("999", 3), static_cast<uint8_t>(3));
}

TEST_CASE(StoiKeepsParsingSettingsValuesThatCarryAnInlineComment)
{
    /* boost::property_tree::ini_parser does not strip an inline comment, so
       "Enable = 0 # Toggle TCP server" reaches stoi with the comment attached.
       A third of settings.example.ini is written that way, which is why stoi
       parses a prefix and TryParse does not. */
    EXPECT_EQ(utils::stoi<uint32_t>(std::string("0 # Toggle TCP server")), 0u);
    EXPECT_EQ(utils::stoi<uint16_t>(std::string("500 ; semicolon tail")), 500u);
    EXPECT_EQ(utils::stoi<uint32_t>(std::string("10 # Minutes")), 10u);
}

TEST_CASE(StoiStillThrowsOnInputWithNoLeadingNumber)
{
    EXPECT_THROW(utils::stoi<uint32_t>(std::string("nope")), std::runtime_error);
    EXPECT_THROW(utils::stoi<uint32_t>(std::string("")), std::runtime_error);
    EXPECT_THROW(utils::stoi<uint8_t>(std::string("300")), std::runtime_error);
}
