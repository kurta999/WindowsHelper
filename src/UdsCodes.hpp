#pragma once

#include <cstdint>

// !\brief The UDS bytes the DID handler compares against, named.
//
// They were written as literals at sixteen places across the read and the write
// path - 0x22, 0x62, 0x2E, 0x6E, 0x7F, 0x78 - so telling the two paths apart
// meant knowing which service byte belonged to which, and the 0x11..0x93 range
// test carried an explanatory comment repeated four times.
namespace uds
{
    // !\brief Service identifiers, as they appear on the wire.
    inline constexpr std::uint8_t kReadDataByIdentifier = 0x22;
    inline constexpr std::uint8_t kWriteDataByIdentifier = 0x2E;
    inline constexpr std::uint8_t kDiagnosticSessionControl = 0x10;

    // !\brief The session this handler asks for before reading or writing.
    inline constexpr std::uint8_t kExtendedDiagnosticSession = 0x03;

    // !\brief A positive response echoes the request's service id plus this.
    inline constexpr std::uint8_t kPositiveResponseOffset = 0x40;

    inline constexpr std::uint8_t kReadPositiveResponse =
        static_cast<std::uint8_t>(kReadDataByIdentifier + kPositiveResponseOffset);   // 0x62
    inline constexpr std::uint8_t kWritePositiveResponse =
        static_cast<std::uint8_t>(kWriteDataByIdentifier + kPositiveResponseOffset);  // 0x6E

    // !\brief A negative response: this byte, the service asked for, the reason.
    inline constexpr std::uint8_t kNegativeResponse = 0x7F;

    // !\brief "Request correctly received, response pending" - the ECU is still
    // working and the requester is expected to keep waiting.
    inline constexpr std::uint8_t kResponsePending = 0x78;

    // !\brief "Request out of range", which this application treats as a
    // rejection rather than as a fault to retry.
    //
    // The same value as kDiagnosticSessionControl and nothing to do with it -
    // one is a service id in a request, the other a reason in a negative
    // response. Both were written as a bare 0x10 in the same file.
    inline constexpr std::uint8_t kRequestOutOfRange = 0x10;

    // !\brief The span ISO 14229 assigns to negative response codes. A third
    // byte inside it is a reason; outside it, the frame is not an NRC at all.
    inline constexpr std::uint8_t kFirstNrc = 0x11;
    inline constexpr std::uint8_t kLastNrc = 0x93;

    // !\brief Whether `code` is a negative response code at all.
    [[nodiscard]] constexpr bool IsNrc(std::uint8_t code)
    {
        return code >= kFirstNrc && code <= kLastNrc;
    }
}
