// Tests for the keypad frame decoder.
//
// These bytes arrive from a device over a serial port, so the only length that
// can be trusted is the one the read reported. The decoder this covers replaced
// a version that started with strncmp(data, "MEAS_DATA", 9) on a buffer that
// could be one byte long, and reinterpret_cast'ed the frame as a packed struct.

#include "TestFramework.hpp"

#include "MacroKeyFrame.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace
{
// !\brief A frame with a correct trailing CRC.
[[nodiscard]] std::string FrameWith(std::uint8_t state, std::vector<std::uint8_t> modifiers,
                                    std::vector<std::uint8_t> keys)
{
    std::string frame;
    frame.push_back(static_cast<char>(state));
    modifiers.resize(8);
    keys.resize(macro_key_frame::key_count);
    for(const auto byte : modifiers)
        frame.push_back(static_cast<char>(byte));
    for(const auto byte : keys)
        frame.push_back(static_cast<char>(byte));

    const auto crc = macro_key_frame::Crc16Modbus(frame);
    frame.push_back(static_cast<char>(crc & 0xFF));
    frame.push_back(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}
}

TEST_CASE(MacroKeyFrameIsNeverReadPastTheLengthTheDeviceSent)
{
    // The prefix test used to read nine bytes whatever the length was, picking
    // up the tail of the previous frame out of the shared receive buffer.
    for(const std::string_view prefix : {"", "M", "ME", "MEAS", "MEAS_DAT"})
    {
        EXPECT_FALSE(macro_key_frame::IsMeasurementFrame(prefix));
        EXPECT_FALSE(macro_key_frame::IsResetFrame(prefix));
        EXPECT_EQ(static_cast<int>(macro_key_frame::Parse(prefix).error),
                  static_cast<int>(macro_key_frame::ParseError::WrongLength));
    }

    EXPECT_TRUE(macro_key_frame::IsMeasurementFrame("MEAS_DATA"));
    EXPECT_TRUE(macro_key_frame::IsMeasurementFrame("MEAS_DATA;12;34"));
}

TEST_CASE(MacroKeyFrameAcceptsOnlyTheExactFrameLength)
{
    const auto frame = FrameWith(0x01, {}, {0x04});
    ASSERT_EQ(frame.size(), macro_key_frame::frame_size);
    EXPECT_EQ(static_cast<int>(macro_key_frame::Parse(frame).error),
              static_cast<int>(macro_key_frame::ParseError::None));

    EXPECT_EQ(static_cast<int>(macro_key_frame::Parse(frame.substr(0, frame.size() - 1)).error),
              static_cast<int>(macro_key_frame::ParseError::WrongLength));
    EXPECT_EQ(static_cast<int>(macro_key_frame::Parse(frame + '\0').error),
              static_cast<int>(macro_key_frame::ParseError::WrongLength));
}

TEST_CASE(MacroKeyFrameReportsBothSidesOfACrcMismatch)
{
    auto frame = FrameWith(0x01, {}, {0x04});
    frame[3] = static_cast<char>(frame[3] ^ 0xFF);  /* corrupt a modifier byte */

    const auto parsed = macro_key_frame::Parse(frame);
    EXPECT_EQ(static_cast<int>(parsed.error), static_cast<int>(macro_key_frame::ParseError::Crc));
    EXPECT_TRUE(parsed.received_crc != parsed.computed_crc);
}

TEST_CASE(MacroKeyFrameCrcIsReadLittleEndianRatherThanFromHostLayout)
{
    const auto frame = FrameWith(0x01, {}, {0x04});
    const auto expected = macro_key_frame::Crc16Modbus(
        std::string_view(frame).substr(0, macro_key_frame::frame_size - 2));

    EXPECT_EQ(macro_key_frame::Parse(frame).received_crc, expected);
    EXPECT_EQ(static_cast<std::uint8_t>(frame[15]), static_cast<std::uint8_t>(expected & 0xFF));
    EXPECT_EQ(static_cast<std::uint8_t>(frame[16]), static_cast<std::uint8_t>((expected >> 8) & 0xFF));
}

TEST_CASE(MacroKeyFrameDecodesModifiersAndKeysByPosition)
{
    // state, lctrl, lshift, lalt, lgui, rctrl, rshift, ralt, rgui, then 6 keys.
    const auto frame = FrameWith(0x02, {0, 1, 0, 0, 0, 0, 1, 0}, {0x04, 0x05});
    const auto parsed = macro_key_frame::Parse(frame);

    ASSERT_EQ(static_cast<int>(parsed.error), static_cast<int>(macro_key_frame::ParseError::None));
    EXPECT_EQ(parsed.frame.state, std::uint8_t{0x02});
    EXPECT_TRUE(parsed.frame.lshift);
    EXPECT_TRUE(parsed.frame.ralt);
    EXPECT_FALSE(parsed.frame.lctrl);
    EXPECT_FALSE(parsed.frame.rgui);
    EXPECT_EQ(parsed.frame.keys[0], std::uint8_t{0x04});
    EXPECT_EQ(parsed.frame.keys[1], std::uint8_t{0x05});
    EXPECT_EQ(parsed.frame.keys[5], std::uint8_t{0});
}

TEST_CASE(MacroKeyFrameKnowsWhenEverythingIsReleased)
{
    // The state byte carries the report id, so it is not part of the answer.
    EXPECT_TRUE(macro_key_frame::IsAllReleased(macro_key_frame::Parse(FrameWith(0x01, {}, {})).frame));
    EXPECT_FALSE(macro_key_frame::IsAllReleased(macro_key_frame::Parse(FrameWith(0x01, {}, {0x04})).frame));
    EXPECT_FALSE(macro_key_frame::IsAllReleased(
        macro_key_frame::Parse(FrameWith(0x01, {1}, {})).frame));
}

TEST_CASE(MacroKeyFrameRecognisesTheFirmwareResetAnnouncement)
{
    /* The announcement is the prefix *and* one specific CRC, a constant that
       predates these tests and whose exact payload is the firmware's business.
       Rather than assume the padding, search for a body that carries it. */
    std::string reset;
    for(int high = 0; high < 256 && reset.empty(); ++high)
    {
        for(int low = 0; low < 256; ++low)
        {
            std::string body = "reset";
            body.resize(macro_key_frame::frame_size - 4, '\0');
            body.push_back(static_cast<char>(high));
            body.push_back(static_cast<char>(low));
            if(macro_key_frame::Crc16Modbus(body) != macro_key_frame::reset_crc)
                continue;

            reset = body;
            reset.push_back(static_cast<char>(macro_key_frame::reset_crc & 0xFF));
            reset.push_back(static_cast<char>((macro_key_frame::reset_crc >> 8) & 0xFF));
            break;
        }
    }

    ASSERT_EQ(reset.size(), macro_key_frame::frame_size);
    EXPECT_TRUE(macro_key_frame::IsResetFrame(reset));

    // A frame that only starts with the prefix is not the announcement.
    std::string impostor = "reset";
    impostor.resize(macro_key_frame::frame_size, '\0');
    EXPECT_FALSE(macro_key_frame::IsResetFrame(impostor));

    // Nor is a short one, which is the read that used to run off the end.
    EXPECT_FALSE(macro_key_frame::IsResetFrame("reset"));
    EXPECT_FALSE(macro_key_frame::IsResetFrame("re"));
    EXPECT_FALSE(macro_key_frame::IsResetFrame(FrameWith(0x01, {}, {})));
}

TEST_CASE(MacroKeyFrameCrcMatchesTheModbusVectors)
{
    // Same algorithm the Modbus code uses, so the two stay interchangeable.
    EXPECT_EQ(macro_key_frame::Crc16Modbus(""), std::uint16_t{0xFFFF});
    EXPECT_EQ(macro_key_frame::Crc16Modbus("123456789"), std::uint16_t{0x4B37});
}
