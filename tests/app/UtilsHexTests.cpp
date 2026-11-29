// Tests for the hex conversion helpers in src/Utils.
//
// These decide what a CAN recording, a Modbus recording, a DID byte array and
// every hex field in the GUI look like, and they are the exact place where a
// stray space or a swapped nibble stops being cosmetic. Until now their format
// was only pinned indirectly, by tests that happened to compare a formatted
// string.

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace
{
[[nodiscard]] std::string HexOf(const std::vector<std::uint8_t>& bytes)
{
    std::string out;
    utils::ConvertHexBufferToString(bytes, out);
    return out;
}

[[nodiscard]] std::string HexOf(const std::vector<std::uint16_t>& words)
{
    std::string out;
    utils::ConvertHexBufferToString(words, out);
    return out;
}

[[nodiscard]] std::string HexOf(const char* data, std::size_t length)
{
    std::string out;
    utils::ConvertHexBufferToString(data, length, out);
    return out;
}
}

/* --- Bytes to text --- */

TEST(UtilsHexTest, BytesAreUppercaseTwoDigitGroupsSeparatedBySingleSpaces)
{
    EXPECT_EQ(HexOf(std::vector<std::uint8_t>{ 0x00 }), "00");
    EXPECT_EQ(HexOf(std::vector<std::uint8_t>{ 0x0F }), "0F");
    EXPECT_EQ(HexOf(std::vector<std::uint8_t>{ 0x11, 0x22, 0x33 }), "11 22 33");
    EXPECT_EQ(HexOf(std::vector<std::uint8_t>{ 0xDE, 0xAD, 0xBE, 0xEF }), "DE AD BE EF");
}

TEST(UtilsHexTest, ThereIsNoTrailingSeparatorAfterTheLastByte)
{
    // A trailing space would end up in every CSV column the recorders write.
    const auto text = HexOf(std::vector<std::uint8_t>{ 0x01, 0x02 });
    ASSERT_FALSE(text.empty());
    EXPECT_NE(text.back(), ' ');
    EXPECT_EQ(text, "01 02");
}

TEST(UtilsHexTest, AnEmptyBufferProducesAnEmptyString)
{
    EXPECT_EQ(HexOf(std::vector<std::uint8_t>{}), "");
    EXPECT_EQ(HexOf(std::vector<std::uint16_t>{}), "");
    EXPECT_EQ(HexOf("", 0), "");
}

TEST(UtilsHexTest, EveryByteValueRoundTripsThroughTheFormatter)
{
    std::vector<std::uint8_t> all(256);
    for(std::size_t index = 0; index < all.size(); ++index)
        all[index] = static_cast<std::uint8_t>(index);

    const auto text = HexOf(all);

    ASSERT_EQ(text.size(), all.size() * 3 - 1) << "two digits per byte plus one separator between";
    for(std::size_t index = 0; index < all.size(); ++index)
    {
        const std::string group = text.substr(index * 3, 2);
        EXPECT_EQ(std::stoul(group, nullptr, 16), index) << "byte " << index << " rendered as " << group;
    }
}

TEST(UtilsHexTest, WordsAreFourDigitGroupsInTheOrderTheyWereGiven)
{
    EXPECT_EQ(HexOf(std::vector<std::uint16_t>{ 0x1234 }), "1234");
    EXPECT_EQ(HexOf(std::vector<std::uint16_t>{ 0x1234, 0xABCD }), "1234 ABCD");
    EXPECT_EQ(HexOf(std::vector<std::uint16_t>{ 0x0001, 0x0010 }), "0001 0010")
        << "leading zeroes have to survive, a register is always four digits";
}

TEST(UtilsHexTest, TheRawPointerOverloadMatchesTheVectorOverload)
{
    const std::vector<std::uint8_t> bytes{ 0x00, 0x7F, 0x80, 0xFF };
    const auto* as_chars = reinterpret_cast<const char*>(bytes.data());

    EXPECT_EQ(HexOf(as_chars, bytes.size()), "00 7F 80 FF")
        << "bytes with the high bit set must not be sign extended";
    EXPECT_EQ(HexOf(as_chars, bytes.size()), HexOf(bytes));
}

TEST(UtilsHexTest, TheRawPointerOverloadHonoursTheLengthRatherThanANulTerminator)
{
    const char embedded[] = { 'A', '\0', 'B' };
    EXPECT_EQ(HexOf(embedded, sizeof(embedded)), "41 00 42");
    EXPECT_EQ(HexOf(embedded, 1), "41");
}

/* --- Text to bytes --- */

template<typename T>
concept HexDestination = requires(std::span<T> output)
{
    utils::ConvertHexStringToBuffer("AA", output);
};

static_assert(HexDestination<std::uint8_t>);
static_assert(!HexDestination<std::uint16_t>);
static_assert(!HexDestination<const std::uint8_t>);

TEST(UtilsHexTest, AHexStringIsDecodedIntoTheBufferAndTheLengthIsReported)
{
    std::array<std::uint8_t, 8> buffer{};
    const auto written = utils::ConvertHexStringToBuffer("1122334455667788", std::span{ buffer });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, 8u);
    EXPECT_EQ(buffer, (std::array<std::uint8_t, 8>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 }));
}

TEST(UtilsHexTest, LowercaseAndMixedCaseHexAreAccepted)
{
    std::array<std::uint8_t, 4> lower{};
    std::array<std::uint8_t, 4> mixed{};
    ASSERT_TRUE(utils::ConvertHexStringToBuffer("deadbeef", std::span{ lower }).has_value());
    ASSERT_TRUE(utils::ConvertHexStringToBuffer("DeAdBeEf", std::span{ mixed }).has_value());
    EXPECT_EQ(lower, (std::array<std::uint8_t, 4>{ 0xDE, 0xAD, 0xBE, 0xEF }));
    EXPECT_EQ(lower, mixed);
}

TEST(UtilsHexTest, AShorterStringOnlyFillsTheFrontOfTheBuffer)
{
    std::array<std::uint8_t, 8> buffer{};
    buffer.fill(0xCC);
    const auto written = utils::ConvertHexStringToBuffer("AABB", std::span{ buffer });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, 2u);
    EXPECT_EQ(buffer[0], 0xAA);
    EXPECT_EQ(buffer[1], 0xBB);
    EXPECT_EQ(buffer[2], 0xCC) << "the rest of the buffer belongs to the caller";
}

TEST(UtilsHexTest, AnEmptyStringWritesNothingAndSucceeds)
{
    std::array<std::uint8_t, 4> buffer{};
    buffer.fill(0x5A);
    const auto written = utils::ConvertHexStringToBuffer("", std::span{ buffer });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, 0u);
    EXPECT_EQ(buffer[0], 0x5A);
}

TEST(UtilsHexTest, AnOddNumberOfDigitsIsRefusedAndTheBufferIsUntouched)
{
    std::array<std::uint8_t, 4> buffer{};
    buffer.fill(0x5A);

    EXPECT_FALSE(utils::ConvertHexStringToBuffer("ABC", std::span{ buffer }).has_value());
    EXPECT_EQ(buffer, (std::array<std::uint8_t, 4>{ 0x5A, 0x5A, 0x5A, 0x5A }));
}

TEST(UtilsHexTest, NonHexCharactersAreRefusedAndTheBufferIsUntouched)
{
    std::array<std::uint8_t, 4> buffer{};
    buffer.fill(0x5A);

    for(const char* input : { "ZZ", "12 34", "0x1234", "12-34", "\t12" })
    {
        EXPECT_FALSE(utils::ConvertHexStringToBuffer(input, std::span{ buffer }).has_value())
            << "accepted '" << input << "'";
        EXPECT_EQ(buffer, (std::array<std::uint8_t, 4>{ 0x5A, 0x5A, 0x5A, 0x5A }))
            << "'" << input << "' still wrote to the buffer";
    }
}

TEST(UtilsHexTest, AStringLongerThanTheBufferIsRefusedRatherThanTruncated)
{
    // This is the guard that keeps a network-supplied hex string from running
    // past a fixed size CAN payload.
    std::array<std::uint8_t, 4> buffer{};
    buffer.fill(0x5A);

    const auto written = utils::ConvertHexStringToBuffer("1122334455", std::span{ buffer });

    EXPECT_FALSE(written.has_value());
    EXPECT_EQ(buffer, (std::array<std::uint8_t, 4>{ 0x5A, 0x5A, 0x5A, 0x5A }));
}

TEST(UtilsHexTest, AFullBufferIsExactlyOnTheLimitAndStillAccepted)
{
    std::array<std::uint8_t, 4> buffer{};
    const auto written = utils::ConvertHexStringToBuffer("11223344", std::span{ buffer });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, buffer.size());
}

TEST(UtilsHexTest, FormattingAndParsingAreInverseOfEachOtherForByteBuffers)
{
    const std::vector<std::uint8_t> original{ 0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF };

    std::string text;
    utils::ConvertHexBufferToString(original, text);
    std::erase(text, ' ');

    std::array<std::uint8_t, 6> parsed{};
    const auto written = utils::ConvertHexStringToBuffer(text, std::span{ parsed });

    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(*written, original.size());
    EXPECT_TRUE(std::equal(original.begin(), original.end(), parsed.begin()));
}

/* --- Colours, the other string format the XML loaders depend on --- */

TEST(UtilsColorTest, NamedColoursAndHexLiteralsBothParse)
{
    EXPECT_EQ(utils::ColorStringToInt("red"), 0xFF0000u);
    EXPECT_EQ(utils::ColorStringToInt("black"), 0x000000u);
    EXPECT_EQ(utils::ColorStringToInt("#123456"), 0x123456u);
    EXPECT_EQ(utils::ColorStringToInt("123456"), 0x123456u);
    EXPECT_EQ(utils::ColorStringToInt("#ABCDEF"), 0xABCDEFu);

    // Cmds.xml and FrameMapping.xml both ship the 0x form.
    EXPECT_EQ(utils::ColorStringToInt("0x8000FF"), 0x8000FFu);
    EXPECT_EQ(utils::ColorStringToInt("0xFF4466"), 0xFF4466u);
    EXPECT_EQ(utils::ColorStringToInt("0xFF"), 0xFFu);
    EXPECT_EQ(utils::ColorStringToInt("0Xff"), 0xFFu);
    EXPECT_EQ(utils::ColorStringToInt("abcdef"), 0xABCDEFu) << "lowercase hex is still hex";
}

TEST(UtilsColorTest, AnUnparseableColourFallsBackToBlackRatherThanRandomBits)
{
    EXPECT_EQ(utils::ColorStringToInt("chartreuse"), 0u);
    EXPECT_EQ(utils::ColorStringToInt("#"), 0u);
    EXPECT_EQ(utils::ColorStringToInt(""), 0u);
}

TEST(UtilsColorTest, KnownColoursComeBackByNameAndTheRestAsHex)
{
    EXPECT_EQ(utils::ColorIntToString(0xFF0000), "red");
    EXPECT_EQ(utils::ColorIntToString(0x123456), "0x123456");

    for(const char* name : { "red", "green", "blue", "orange", "white", "black", "pink" })
        EXPECT_EQ(utils::ColorIntToString(utils::ColorStringToInt(name)), name);
}

/* --- Scalars, the string format every settings.ini value arrives in --- */

TEST(UtilsScalarTest, TheUsualWaysOfWritingTrueAndFalseAreUnderstood)
{
    EXPECT_TRUE(utils::stob(std::string("true")));
    EXPECT_TRUE(utils::stob(std::string("1")));
    EXPECT_TRUE(utils::stob(std::string("yes")));
    EXPECT_FALSE(utils::stob(std::string("false")));
    EXPECT_FALSE(utils::stob(std::string("0")));
}

TEST(UtilsScalarTest, ASettingThatIsPresentButBlankIsOff)
{
    // A user who clears a value has turned the setting off. Reading it as true
    // silently enabled compression and hashing on entries that left it empty.
    EXPECT_FALSE(utils::stob(std::string("")));
    EXPECT_FALSE(utils::stob(""));
    EXPECT_FALSE(utils::stob(static_cast<const char*>(nullptr)));
}

TEST(UtilsScalarTest, TheTruthTestLooksOnlyAtTheFirstCharacterAndIsCaseSensitive)
{
    // Both are quirks rather than intentions, but settings files in the wild
    // depend on them, so they are pinned rather than quietly changed.
    EXPECT_FALSE(utils::stob(std::string("0xFF"))) << "a leading '0' wins over the rest";
    EXPECT_TRUE(utils::stob(std::string("False"))) << "only lowercase 'false' is false";
    EXPECT_TRUE(utils::stob(std::string("no"))) << "anything unrecognised counts as true";
}

TEST(UtilsScalarTest, ANumericSettingIsParsedAsANumberRatherThanATruthValue)
{
    // BufferSize used to be loaded through stob into a bool, which turned every
    // non-zero size into 1 MB. Sizes have to survive as sizes.
    EXPECT_EQ(utils::stoi<size_t>(std::string("16")), size_t{16});
    EXPECT_EQ(utils::stoi<size_t>(std::string("1")), size_t{1});
    EXPECT_EQ(utils::stoi<size_t>(std::string("0")), size_t{0});
}

TEST(UtilsScalarTest, ANumericSettingThatIsBlankOrNotANumberIsRefusedRatherThanGuessed)
{
    EXPECT_THROW((void)utils::stoi<size_t>(std::string("")), std::runtime_error);
    EXPECT_THROW((void)utils::stoi<size_t>(std::string("plenty")), std::runtime_error);
    EXPECT_THROW((void)utils::stoi<uint8_t>(std::string("300")), std::runtime_error)
        << "a value the target type cannot hold is out of range, not truncated";
}
