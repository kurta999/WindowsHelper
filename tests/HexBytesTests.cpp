#include "TestFramework.hpp"

#include "utils/HexBytes.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace
{
std::vector<uint8_t> Bytes(std::initializer_list<uint8_t> values)
{
    return std::vector<uint8_t>(values);
}
}

TEST_CASE(ParseHexBytesReadsPlainDigits)
{
    const auto bytes = utils::ParseHexBytes("DEADBEEF", 8);
    EXPECT_TRUE(bytes.has_value());
    EXPECT_TRUE(*bytes == Bytes({ 0xDE, 0xAD, 0xBE, 0xEF }));
}

TEST_CASE(ParseHexBytesAcceptsBothSeparatorsEverywhere)
{
    /* Spaces were stripped by every call site, dots by the raw UDS dialog
       alone, so the same text was valid in one field and rejected in the
       next. */
    const auto spaced = utils::ParseHexBytes("AA BB CC", 8);
    const auto dotted = utils::ParseHexBytes("AA.BB.CC", 8);
    const auto mixed = utils::ParseHexBytes(" AA. BB .CC ", 8);

    EXPECT_TRUE(spaced.has_value());
    EXPECT_TRUE(*spaced == Bytes({ 0xAA, 0xBB, 0xCC }));
    EXPECT_TRUE(dotted == spaced);
    EXPECT_TRUE(mixed == spaced);
}

TEST_CASE(ParseHexBytesRejectsWhatIsNotHex)
{
    EXPECT_FALSE(utils::ParseHexBytes("AAZZ", 8).has_value());
    EXPECT_FALSE(utils::ParseHexBytes("0x1234", 8).has_value());
}

TEST_CASE(ParseHexBytesRejectsAnOddNumberOfDigits)
{
    /* boost::algorithm::unhex throws on a trailing half-byte; a caller that
       took the exception for "no bytes" would have sent nothing anyway. */
    EXPECT_FALSE(utils::ParseHexBytes("ABC", 8).has_value());
}

TEST_CASE(ParseHexBytesRejectsInputThatIsEmptyOnceStripped)
{
    EXPECT_FALSE(utils::ParseHexBytes("", 8).has_value());
    EXPECT_FALSE(utils::ParseHexBytes("  . . ", 8).has_value());
}

TEST_CASE(ParseHexBytesCutsInputLongerThanTheLimit)
{
    /* The TX grid cell already did this by hand: a classic CAN frame carries
       eight bytes, and anything past them was dropped rather than refused. */
    const auto bytes = utils::ParseHexBytes("00112233445566778899", 8);
    EXPECT_TRUE(bytes.has_value());
    EXPECT_EQ(bytes->size(), static_cast<size_t>(8));
    EXPECT_TRUE(*bytes == Bytes({ 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77 }));
}

TEST_CASE(ParseHexBytesCountsBytesRatherThanCharacters)
{
    /* The length used to be taken from the input string, so a failed decode
       put that many uninitialised stack bytes on the CAN bus. */
    const auto bytes = utils::ParseHexBytes("01 02 03", 8);
    EXPECT_TRUE(bytes.has_value());
    EXPECT_EQ(bytes->size(), static_cast<size_t>(3));
}

TEST_CASE(StripHexSeparatorsLeavesEverythingElseAlone)
{
    EXPECT_EQ(utils::StripHexSeparators("1A .2B "), std::string("1A2B"));
    EXPECT_EQ(utils::StripHexSeparators("DELAY:100"), std::string("DELAY:100"));
}
