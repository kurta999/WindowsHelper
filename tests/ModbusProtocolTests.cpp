#include <gtest/gtest.h>

#include "ModbusProtocol.hpp"

namespace
{
constexpr uint8_t kUnit = 0x11;
constexpr uint8_t kReadHolding = 0x03;
constexpr uint8_t kReadInput = 0x04;
constexpr uint8_t kReadInputStatus = 0x02;

std::vector<uint8_t> WithCrc(std::vector<uint8_t> frame)
{
    modbus::AppendCrc(frame);
    return frame;
}
}

TEST(ModbusProtocol, BuildsRtuReadHoldingRegisterRequestWithSingleByteSlaveAndFunction)
{
    const modbus::FrameResult frame = modbus::BuildReadRequest(modbus::Transport::Rtu, 0x2222, kUnit, kReadHolding, 0x0010, 2);

    ASSERT_TRUE(frame.Ok());
    ASSERT_EQ(frame.frame.size(), 8);
    EXPECT_EQ(frame.frame[0], kUnit);
    EXPECT_EQ(frame.frame[1], kReadHolding);
    EXPECT_EQ(frame.frame[2], 0x00);
    EXPECT_EQ(frame.frame[3], 0x10);
    EXPECT_EQ(frame.frame[4], 0x00);
    EXPECT_EQ(frame.frame[5], 0x02);
    EXPECT_EQ(modbus::Crc16(frame.frame.begin(), frame.frame.end() - 2),
        static_cast<uint16_t>((frame.frame[7] << 8) | frame.frame[6]));
}

TEST(ModbusProtocol, BuildsTcpReadHoldingRegisterRequestWithMbapHeaderAndNoCrc)
{
    const modbus::FrameResult frame = modbus::BuildReadRequest(modbus::Transport::Tcp, 0x1234, kUnit, kReadHolding, 0x0010, 2);

    ASSERT_TRUE(frame.Ok());
    EXPECT_EQ(frame.frame, (std::vector<uint8_t>{
        0x12, 0x34,
        0x00, 0x00,
        0x00, 0x06,
        kUnit,
        kReadHolding,
        0x00, 0x10,
        0x00, 0x02,
    }));
}

TEST(ModbusProtocol, RejectsOutOfRangeReadRequests)
{
    EXPECT_EQ(modbus::BuildReadRequest(modbus::Transport::Rtu, 0, kUnit, kReadHolding, 0, 0).error,
        modbus::ProtocolError::InvalidRequestRange);
    EXPECT_EQ(modbus::BuildReadRequest(modbus::Transport::Rtu, 0, kUnit, kReadHolding, 0, 126).error,
        modbus::ProtocolError::InvalidRequestRange);
    EXPECT_EQ(modbus::BuildReadRequest(modbus::Transport::Rtu, 0, kUnit, kReadHolding, 0xFFFF, 2).error,
        modbus::ProtocolError::InvalidRequestRange);

    EXPECT_TRUE(modbus::BuildReadRequest(modbus::Transport::Rtu, 0, kUnit, kReadHolding, 0xFFFF, 1).Ok());
}

TEST(ModbusProtocol, BitReadsUseThePackedBitLimit)
{
    for(const auto function : { modbus::FC_ReadCoilStatus, modbus::FC_ReadInputStatus })
    {
        EXPECT_TRUE(modbus::BuildReadRequest(modbus::Transport::Tcp, 0, kUnit, function, 0, 2000).Ok());
        EXPECT_EQ(modbus::BuildReadRequest(modbus::Transport::Tcp, 0, kUnit, function, 0, 2001).error,
            modbus::ProtocolError::InvalidRequestRange);
    }
}

TEST(ModbusProtocol, ParsesRtuHoldingRegisterResponse)
{
    const std::vector<uint8_t> response = WithCrc({ kUnit, kReadHolding, 0x04, 0x12, 0x34, 0xAB, 0xCD });

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, response, kUnit, kReadHolding, 2);

    ASSERT_TRUE(parsed.Ok());
    EXPECT_EQ(parsed.registers, (std::vector<uint16_t>{ 0x1234, 0xABCD }));
}

TEST(ModbusProtocol, ParsesTcpInputRegisterResponse)
{
    const std::vector<uint8_t> response = {
        0x00, 0x01,
        0x00, 0x00,
        0x00, 0x07,
        kUnit,
        kReadInput,
        0x04,
        0x00, 0x01,
        0x00, 0x02,
    };

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Tcp, response, kUnit, kReadInput, 2);

    ASSERT_TRUE(parsed.Ok());
    EXPECT_EQ(parsed.registers, (std::vector<uint16_t>{ 1, 2 }));
}

TEST(ModbusProtocol, ParsesPackedInputStatusBitsForTcpAndRtu)
{
    const std::vector<uint8_t> tcp_response = {
        0x00, 0x01, 0x00, 0x00, 0x00, 0x05,
        kUnit, kReadInputStatus, 0x02, 0x55, 0x01,
    };
    const modbus::BitParseResult tcp =
        modbus::ParseReadBitsResponse(modbus::Transport::Tcp, tcp_response, kUnit, kReadInputStatus, 9);
    ASSERT_TRUE(tcp.Ok());
    EXPECT_EQ(tcp.packed_bits, (std::vector<uint8_t>{ 0x55, 0x01 }));

    const std::vector<uint8_t> rtu_response = WithCrc({ kUnit, kReadInputStatus, 0x01, 0xA5 });
    const modbus::BitParseResult rtu =
        modbus::ParseReadBitsResponse(modbus::Transport::Rtu, rtu_response, kUnit, kReadInputStatus, 8);
    ASSERT_TRUE(rtu.Ok());
    EXPECT_EQ(rtu.packed_bits, (std::vector<uint8_t>{ 0xA5 }));
}

TEST(ModbusProtocol, RejectsInputStatusByteCountMismatchAndReportsException)
{
    const std::vector<uint8_t> wrong_count = WithCrc({ kUnit, kReadInputStatus, 0x01, 0xFF });
    EXPECT_EQ(modbus::ParseReadBitsResponse(modbus::Transport::Rtu, wrong_count, kUnit, kReadInputStatus, 9).error,
        modbus::ProtocolError::ByteCountMismatch);

    const std::vector<uint8_t> exception = WithCrc({ kUnit, static_cast<uint8_t>(kReadInputStatus | 0x80), 0x02 });
    const modbus::BitParseResult parsed =
        modbus::ParseReadBitsResponse(modbus::Transport::Rtu, exception, kUnit, kReadInputStatus, 8);
    EXPECT_EQ(parsed.error, modbus::ProtocolError::ExceptionResponse);
    EXPECT_EQ(parsed.exception_code, 0x02);
}

TEST(ModbusProtocol, RejectsRtuResponseWithBadCrc)
{
    std::vector<uint8_t> response = WithCrc({ kUnit, kReadHolding, 0x02, 0x00, 0x01 });
    response.back() ^= 0xFF;

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, response, kUnit, kReadHolding, 1);

    EXPECT_EQ(parsed.error, modbus::ProtocolError::Crc);
}

TEST(ModbusProtocol, RejectsTcpResponseWithInvalidMbapLength)
{
    const std::vector<uint8_t> response = {
        0x00, 0x01,
        0x00, 0x00,
        0x00, 0x06,
        kUnit,
        kReadHolding,
        0x04,
        0x00, 0x01,
        0x00, 0x02,
    };

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Tcp, response, kUnit, kReadHolding, 2);

    EXPECT_EQ(parsed.error, modbus::ProtocolError::MbapLength);
}

TEST(ModbusProtocol, ReportsRtuModbusExceptionResponses)
{
    const std::vector<uint8_t> response = WithCrc({ kUnit, static_cast<uint8_t>(kReadHolding | 0x80), 0x02 });

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, response, kUnit, kReadHolding, 1);

    EXPECT_EQ(parsed.error, modbus::ProtocolError::ExceptionResponse);
    EXPECT_EQ(parsed.exception_code, 0x02);
}

TEST(ModbusProtocol, ReportsTcpModbusExceptionResponses)
{
    const std::vector<uint8_t> response = {
        0x00, 0x01,
        0x00, 0x00,
        0x00, 0x03,
        kUnit,
        static_cast<uint8_t>(kReadHolding | 0x80),
        0x02,
    };

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Tcp, response, kUnit, kReadHolding, 1);

    EXPECT_EQ(parsed.error, modbus::ProtocolError::ExceptionResponse);
    EXPECT_EQ(parsed.exception_code, 0x02);
}

TEST(ModbusProtocol, RejectsWrongUnitAndWrongFunction)
{
    const std::vector<uint8_t> wrong_unit = WithCrc({ 0x22, kReadHolding, 0x02, 0x00, 0x01 });
    EXPECT_EQ(modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, wrong_unit, kUnit, kReadHolding, 1).error,
        modbus::ProtocolError::WrongUnitId);

    const std::vector<uint8_t> wrong_function = WithCrc({ kUnit, kReadInput, 0x02, 0x00, 0x01 });
    EXPECT_EQ(modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, wrong_function, kUnit, kReadHolding, 1).error,
        modbus::ProtocolError::WrongFunction);
}

TEST(ModbusProtocol, RejectsByteCountMismatchAndOddByteCount)
{
    const std::vector<uint8_t> too_few_bytes = WithCrc({ kUnit, kReadHolding, 0x02, 0x00, 0x01 });
    EXPECT_EQ(modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, too_few_bytes, kUnit, kReadHolding, 2).error,
        modbus::ProtocolError::ByteCountMismatch);

    const std::vector<uint8_t> odd_byte_count = WithCrc({ kUnit, kReadHolding, 0x03, 0x00, 0x01, 0x02 });
    EXPECT_EQ(modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, odd_byte_count, kUnit, kReadHolding, 1).error,
        modbus::ProtocolError::ByteCountMismatch);
}

TEST(ModbusProtocol, ParsesRtuFrameAfterSerialLayerAlreadyRemovedCrc)
{
    const std::vector<uint8_t> response_without_crc = { kUnit, kReadHolding, 0x02, 0xBE, 0xEF };

    const modbus::RegisterParseResult parsed =
        modbus::ParseReadRegistersResponse(modbus::Transport::Rtu, response_without_crc, kUnit, kReadHolding, 1, false);

    ASSERT_TRUE(parsed.Ok());
    EXPECT_EQ(parsed.registers, (std::vector<uint16_t>{ 0xBEEF }));
}

/* The write builders and the response-length logic lived inside
   ModbusMasterSerialPort, where exercising them meant driving a port. */

TEST(ModbusProtocol, BuildsRtuWriteCoilFrameWithTheTwoMagicValues)
{
    const auto on = modbus::BuildWriteCoilRequest(modbus::Transport::Rtu, 0, kUnit, 0x0013, true);
    ASSERT_TRUE(on.Ok());
    EXPECT_EQ(on.frame, WithCrc({ kUnit, 0x05, 0x00, 0x13, 0xFF, 0x00 }));

    const auto off = modbus::BuildWriteCoilRequest(modbus::Transport::Rtu, 0, kUnit, 0x0013, false);
    ASSERT_TRUE(off.Ok());
    EXPECT_EQ(off.frame, WithCrc({ kUnit, 0x05, 0x00, 0x13, 0x00, 0x00 }));
}

TEST(ModbusProtocol, BuildsTcpWriteCoilFrameWithMbapHeaderAndNoCrc)
{
    const auto frame = modbus::BuildWriteCoilRequest(modbus::Transport::Tcp, 0xABCD, kUnit, 0x0013, true);
    ASSERT_TRUE(frame.Ok());
    EXPECT_EQ(frame.frame, (std::vector<uint8_t>{
        0xAB, 0xCD, 0x00, 0x00, 0x00, 0x06, kUnit, 0x05, 0x00, 0x13, 0xFF, 0x00 }));
}

TEST(ModbusProtocol, OneRegisterBecomesAWriteSingleFrame)
{
    const auto frame = modbus::BuildWriteRegistersRequest(modbus::Transport::Rtu, 0, kUnit,
        0x0010, { 0xBEEF });
    ASSERT_TRUE(frame.Ok());
    EXPECT_EQ(frame.frame, WithCrc({ kUnit, 0x06, 0x00, 0x10, 0xBE, 0xEF }));
}

TEST(ModbusProtocol, SeveralRegistersBecomeAWriteMultipleFrame)
{
    const auto frame = modbus::BuildWriteRegistersRequest(modbus::Transport::Tcp, 0x0001, kUnit,
        0x0010, { 0x1122, 0x3344 });
    ASSERT_TRUE(frame.Ok());
    /* MBAP length is unit + fc + offset + count + byte count + 4 payload bytes. */
    EXPECT_EQ(frame.frame, (std::vector<uint8_t>{
        0x00, 0x01, 0x00, 0x00, 0x00, 0x0B,
        kUnit, 0x10, 0x00, 0x10, 0x00, 0x02, 0x04, 0x11, 0x22, 0x33, 0x44 }));
}

TEST(ModbusProtocol, RejectsWritesTheProtocolCannotCarry)
{
    using modbus::Transport;
    EXPECT_EQ(modbus::BuildWriteRegistersRequest(Transport::Rtu, 0, kUnit, 0, {}).error,
        modbus::ProtocolError::InvalidRequestRange);
    EXPECT_EQ(modbus::BuildWriteRegistersRequest(Transport::Rtu, 0, kUnit, 0,
        std::vector<uint16_t>(124, 0)).error, modbus::ProtocolError::InvalidRequestRange);
    EXPECT_EQ(modbus::BuildWriteRegistersRequest(Transport::Rtu, 0, kUnit, 0xFFFF,
        { 1, 2 }).error, modbus::ProtocolError::InvalidRequestRange);

    EXPECT_TRUE(modbus::BuildWriteRegistersRequest(Transport::Rtu, 0, kUnit, 0,
        std::vector<uint16_t>(123, 0)).Ok());
    EXPECT_TRUE(modbus::BuildWriteRegistersRequest(Transport::Rtu, 0, kUnit, 0xFFFF, { 1 }).Ok());
}

TEST(ModbusProtocol, RtuResponseLengthFollowsTheFunctionCode)
{
    using modbus::ExpectedResponseLength;
    using enum modbus::Transport;

    /* Not decidable yet. */
    EXPECT_EQ(ExpectedResponseLength(Rtu, {}), 0u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit }), 0u);

    /* An exception is always five bytes; a read announces its byte count at
       offset 2 and needs that byte before it can answer. */
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x83 }), 5u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x03 }), 0u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x03, 0x04 }), 9u);

    /* The three writes echo eight bytes. */
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x05 }), 8u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x06 }), 8u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x10 }), 8u);

    /* A custom function code has no length field: the first CRC-bearing chunk
       is delivered as it stands, once it could hold one. */
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x41, 0x01 }), 0u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x41, 0x01, 0x02, 0x03 }), 5u);
    EXPECT_EQ(ExpectedResponseLength(Rtu, { kUnit, 0x41, 0x01, 0x02, 0x03, 0x04 }), 6u);
}

TEST(ModbusProtocol, TcpResponseLengthComesFromTheMbapHeader)
{
    using modbus::ExpectedResponseLength;
    using enum modbus::Transport;

    EXPECT_EQ(ExpectedResponseLength(Tcp, { 0x00, 0x01, 0x00, 0x00, 0x00 }), 0u);
    EXPECT_EQ(ExpectedResponseLength(Tcp, { 0x00, 0x01, 0x00, 0x00, 0x00, 0x06 }), 12u);

    /* A length no real frame can have stops framing and delivers the buffer
       as it stands rather than waiting for bytes that will never come. */
    const std::vector<uint8_t> insane{ 0x00, 0x01, 0x00, 0x00, 0xFF, 0xFF, 0xAA };
    EXPECT_EQ(ExpectedResponseLength(Tcp, insane), insane.size());
}

