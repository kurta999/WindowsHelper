#include "TestFramework.hpp"

#include "UdsCodes.hpp"

#include <cstdint>

/* These pin what the two DID pending-response loops did as chains of else-ifs,
   including the parts that look accidental. Any deliberate change to how a
   response is read should break one of these first. */

namespace
{
using uds::ResponseKind;

ResponseKind Read(std::uint8_t b0, std::uint8_t b1, std::uint8_t b2)
{
    return uds::ClassifyPendingResponse(uds::kReadDataByIdentifier, b0, b1, b2);
}

ResponseKind Write(std::uint8_t b0, std::uint8_t b1, std::uint8_t b2)
{
    return uds::ClassifyPendingResponse(uds::kWriteDataByIdentifier, b0, b1, b2);
}
}

TEST_CASE(PositiveResponseIsTheServiceIdPlusForty)
{
    EXPECT_TRUE(uds::kReadPositiveResponse == 0x62);
    EXPECT_TRUE(uds::kWritePositiveResponse == 0x6E);
    EXPECT_TRUE(uds::kSessionPositiveResponse == 0x50);
}

TEST_CASE(TheTwoMeaningsOfTenAreDistinctConstants)
{
    /* Both are 0x10. One is a service id, the other a negative response code,
       and they have nothing to do with each other. */
    EXPECT_TRUE(uds::kDiagnosticSessionControl == uds::kGeneralReject);
}

TEST_CASE(NegativeResponseCodesCarryTheValuesIso14229Assigns)
{
    /* 0x10 is generalReject, not requestOutOfRange - which is 0x31. Naming
       0x10 "request out of range" is the mistake this table exists to stop. */
    EXPECT_TRUE(uds::kGeneralReject == 0x10);
    EXPECT_TRUE(uds::kServiceNotSupported == 0x11);
    EXPECT_TRUE(uds::kConditionsNotCorrect == 0x22);
    EXPECT_TRUE(uds::kRequestOutOfRange == 0x31);
    EXPECT_TRUE(uds::kSecurityAccessDenied == 0x33);
    EXPECT_TRUE(uds::kResponsePending == 0x78);
}

TEST_CASE(NrcRangeIsInclusiveAtBothEnds)
{
    EXPECT_TRUE(uds::IsNrc(0x11));
    EXPECT_TRUE(uds::IsNrc(0x93));
    EXPECT_TRUE(uds::IsNrc(0x78));
    /* generalReject is a real NRC that this range test excludes. */
    EXPECT_TRUE(!uds::IsNrc(uds::kGeneralReject));
    EXPECT_TRUE(!uds::IsNrc(0x94));
    EXPECT_TRUE(!uds::IsNrc(0x00));
}

TEST_CASE(ReadAndWritePositiveResponsesAreNotConfusedForEachOther)
{
    EXPECT_TRUE(Read(0x62, 0x00, 0x00) == ResponseKind::Positive);
    EXPECT_TRUE(Write(0x6E, 0x00, 0x00) == ResponseKind::Positive);

    /* A write's positive response arriving during a read is not a success. */
    EXPECT_TRUE(Read(0x6E, 0x00, 0x00) != ResponseKind::Positive);
    EXPECT_TRUE(Write(0x62, 0x00, 0x00) != ResponseKind::Positive);
}

TEST_CASE(PendingNeedsTheMatchingServiceId)
{
    EXPECT_TRUE(Read(0x7F, uds::kReadDataByIdentifier, uds::kResponsePending)
        == ResponseKind::Pending);
    EXPECT_TRUE(Write(0x7F, uds::kWriteDataByIdentifier, uds::kResponsePending)
        == ResponseKind::Pending);

    /* Byte 1 naming the other service is not this request's pending. 0x78 is
       inside the NRC range but the service id does not match, so it is not
       NegativeOther either. */
    EXPECT_TRUE(Read(0x7F, uds::kWriteDataByIdentifier, uds::kResponsePending)
        == ResponseKind::Unexpected);
}

TEST_CASE(RejectedIsTestedBeforeTheGeneralNrcAndIgnoresTheServiceId)
{
    EXPECT_TRUE(Read(0x7F, uds::kReadDataByIdentifier, uds::kGeneralReject)
        == ResponseKind::Rejected);

    /* Byte 1 naming a service this request never sent still reads as Rejected,
       because the chain checks byte 2 alone. Inherited, not designed. */
    EXPECT_TRUE(Read(0x7F, uds::kWriteDataByIdentifier, uds::kGeneralReject)
        == ResponseKind::Rejected);
}

TEST_CASE(GeneralNrcNeedsBothTheServiceIdAndTheRange)
{
    EXPECT_TRUE(Read(0x7F, uds::kReadDataByIdentifier, 0x31) == ResponseKind::NegativeOther);
    EXPECT_TRUE(Read(0x7F, uds::kReadDataByIdentifier, 0x93) == ResponseKind::NegativeOther);

    /* Outside the range: not an NRC, so not a negative response. */
    EXPECT_TRUE(Read(0x7F, uds::kReadDataByIdentifier, 0x94) == ResponseKind::Unexpected);
}

TEST_CASE(ByteZeroIsNotRequiredToBeSevenFAnywhereExceptThePositiveCheck)
{
    /* The loops never check that byte 0 is 0x7F before reading bytes 1 and 2,
       so a frame that is not a negative response at all still classifies as
       one. This is what the code does today; the test exists so that changing
       it is a decision rather than an accident. */
    EXPECT_TRUE(Read(0x00, uds::kReadDataByIdentifier, uds::kResponsePending)
        == ResponseKind::Pending);
    EXPECT_TRUE(Read(0xAB, 0x00, uds::kGeneralReject) == ResponseKind::Rejected);
}

TEST_CASE(AnUnrelatedFrameIsUnexpected)
{
    EXPECT_TRUE(Read(0x00, 0x00, 0x00) == ResponseKind::Unexpected);
    EXPECT_TRUE(Read(uds::kSessionPositiveResponse, 0x03, 0x00) == ResponseKind::Unexpected);
}
