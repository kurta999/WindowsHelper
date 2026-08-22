#include "TestFramework.hpp"

#include "CanModels.hpp"

#include <cstdint>
#include <string>

namespace
{
CanTxEntry MakeTxEntry()
{
    std::uint8_t payload[] = { 0xDE, 0xAD, 0xBE, 0xEF };
    CanTxEntry entry(0x100, payload, static_cast<std::uint8_t>(sizeof(payload)),
        /*period_*/ 250, /*log_level_*/ 3, /*favourite_level_*/ 2, std::string("brake pressure"),
        /*color_*/ std::optional<std::uint32_t>{ 0x00FF0000 },
        /*bg_color_*/ std::optional<std::uint32_t>{ 0x0000FF00 },
        /*is_bold_*/ std::optional<bool>{ true },
        /*scale*/ std::optional<float>{ 1.75F },
        /*font_face*/ std::optional<std::string>{ "Consolas" });

    /* Runtime state a copy must carry and a duplicate must not. */
    entry.count = 42;
    entry.send = true;
    entry.single_shot = true;
    entry.last_execution = std::chrono::steady_clock::now();
    return entry;
}
}

// The copy constructor used to increment the frame ID and drop m_scale and
// m_font_face, so no copy of a TX entry described the same frame as the entry
// it came from.
TEST_CASE(CanTxEntryCopyIsAFaithfulCopy)
{
    const CanTxEntry source = MakeTxEntry();
    const CanTxEntry copy = source;

    EXPECT_EQ(copy.id, source.id);
    EXPECT_EQ(copy.data, source.data);
    EXPECT_EQ(copy.comment, source.comment);
    EXPECT_EQ(copy.period, source.period);
    EXPECT_EQ(copy.log_level, source.log_level);
    EXPECT_EQ(copy.favourite_level, source.favourite_level);
    EXPECT_EQ(copy.count, source.count);
    EXPECT_TRUE(copy.last_execution == source.last_execution);
    EXPECT_EQ(copy.send, source.send);
    EXPECT_EQ(copy.single_shot, source.single_shot);
}

TEST_CASE(CanTxEntryCopyKeepsPresentation)
{
    const CanTxEntry source = MakeTxEntry();
    const CanTxEntry copy = source;

    EXPECT_TRUE(copy.m_color == source.m_color);
    EXPECT_TRUE(copy.m_bg_color == source.m_bg_color);
    EXPECT_EQ(copy.m_is_bold, source.m_is_bold);
    EXPECT_EQ(copy.m_scale, source.m_scale);
    EXPECT_EQ(copy.m_font_face, source.m_font_face);
}

// What the TX list's Copy button actually wants, now that it has to ask for it.
TEST_CASE(CanTxEntryDuplicateTakesTheNextFrameId)
{
    const CanTxEntry source = MakeTxEntry();
    const CanTxEntry duplicate = source.Duplicate();

    EXPECT_EQ(duplicate.id, source.id + 1);
    EXPECT_EQ(source.id, std::uint32_t{ 0x100 });
}

TEST_CASE(CanTxEntryDuplicateKeepsConfigurationAndPresentation)
{
    const CanTxEntry source = MakeTxEntry();
    const CanTxEntry duplicate = source.Duplicate();

    EXPECT_EQ(duplicate.data, source.data);
    EXPECT_EQ(duplicate.comment, source.comment);
    EXPECT_EQ(duplicate.period, source.period);
    EXPECT_EQ(duplicate.log_level, source.log_level);
    EXPECT_EQ(duplicate.favourite_level, source.favourite_level);
    EXPECT_TRUE(duplicate.m_color == source.m_color);
    EXPECT_TRUE(duplicate.m_bg_color == source.m_bg_color);
    EXPECT_EQ(duplicate.m_is_bold, source.m_is_bold);
    EXPECT_EQ(duplicate.m_scale, source.m_scale);
    EXPECT_EQ(duplicate.m_font_face, source.m_font_face);
}

TEST_CASE(CanTxEntryDuplicateStartsWithNoSendHistory)
{
    const CanTxEntry source = MakeTxEntry();
    const CanTxEntry duplicate = source.Duplicate();

    EXPECT_EQ(duplicate.count, std::size_t{ 0 });
    EXPECT_TRUE(duplicate.last_execution == std::chrono::steady_clock::time_point{});
    EXPECT_FALSE(duplicate.send);
    EXPECT_FALSE(duplicate.single_shot);
}

TEST_CASE(CanTxEntryDuplicateDoesNotDisturbTheOriginal)
{
    CanTxEntry source = MakeTxEntry();
    const CanTxEntry duplicate = source.Duplicate();
    (void)duplicate;

    EXPECT_EQ(source.id, std::uint32_t{ 0x100 });
    EXPECT_EQ(source.count, std::size_t{ 42 });
    EXPECT_TRUE(source.send);
}
