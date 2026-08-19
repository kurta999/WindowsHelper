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


