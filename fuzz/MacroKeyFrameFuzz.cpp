// The keypad frame decoder reads bytes a device put on a serial line, with
// whatever length the read reported. Everything it does has to stay inside that
// length, so the interesting input is a frame of the wrong size.

#include "MacroKeyFrame.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    const std::string_view frame(reinterpret_cast<const char*>(data), size);

    (void)macro_key_frame::IsMeasurementFrame(frame);
    (void)macro_key_frame::IsResetFrame(frame);
    (void)macro_key_frame::Crc16Modbus(frame);

    const auto parsed = macro_key_frame::Parse(frame);
    if(parsed.error == macro_key_frame::ParseError::None)
        (void)macro_key_frame::IsAllReleased(parsed.frame);

    return 0;
}
