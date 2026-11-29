#include "TestFramework.hpp"

#include "ModbusValueIo.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace
{
std::unique_ptr<ModbusItem> MakeItem(const std::string& name, ModbusBitfieldType type)
{
    ModbusMapping mapping;
    return std::make_unique<ModbusItem>(name, uint8_t{ 0 }, std::size_t{ 0 }, type,
        ModbusValueFormat::MVF_DEC, std::string{}, mapping, 0, 0, 0);
}

// !\brief Two coils and three holding registers, all unread.
ModbusDeviceLayout MakeLayout()
{
    ModbusDeviceLayout layout;
    layout.coils.push_back(MakeItem("Relay1", MBT_BOOL));
    layout.coils.push_back(MakeItem("Relay2", MBT_BOOL));
    layout.holding.push_back(MakeItem("Setpoint", MBT_UI16));
    layout.holding.push_back(MakeItem("Gain", MBT_FLOAT));
    layout.holding.push_back(MakeItem("Serial", MBT_UI64));
    layout.input.push_back(MakeItem("Reading", MBT_UI16));
    return layout;
}
}

TEST_CASE(ModbusValueIoFormatWritesEverySectionHeading)
{
    const ModbusDeviceLayout layout = MakeLayout();
    const std::string text = modbus_values::Format(layout);

    EXPECT_TRUE(text.find("Coils\n") != std::string::npos);
    EXPECT_TRUE(text.find("Input Status\n") != std::string::npos);
    EXPECT_TRUE(text.find("Holding Registers\n") != std::string::npos);
    EXPECT_TRUE(text.find("Input Registers\n") != std::string::npos);
    EXPECT_TRUE(text.find("Relay1: false\n") != std::string::npos);
    EXPECT_TRUE(text.find("Reading: 0\n") != std::string::npos);
}

TEST_CASE(ModbusValueIoExportsAWideIntegerWithoutLosingDigits)
{
    ModbusDeviceLayout layout = MakeLayout();
    /* A ternary that made both arms float used to round this to 17 significant
       digits before it was written. */
    layout.holding[2]->m_Value.SetInteger(9007199254740993ULL);

    EXPECT_TRUE(modbus_values::Format(layout).find("Serial: 9007199254740993\n") != std::string::npos);
}

TEST_CASE(ModbusValueIoRoundTripsThroughFormatAndApply)
{
    ModbusDeviceLayout source = MakeLayout();
    source.coils[1]->m_Value.SetInteger(1);
    source.holding[0]->m_Value.SetInteger(4242);
    source.holding[1]->m_Value.SetFloat(2.0f);
    source.holding[2]->m_Value.SetInteger(9007199254740993ULL);

    ModbusDeviceLayout target = MakeLayout();
    const auto writes = modbus_values::Apply(target, modbus_values::Format(source));

    EXPECT_EQ(target.coils[1]->m_Value.Integer(), 1ULL);
    EXPECT_EQ(target.holding[0]->m_Value.Integer(), 4242ULL);
    EXPECT_EQ(target.holding[1]->m_Value.Float(), 2.0f);
    EXPECT_EQ(target.holding[2]->m_Value.Integer(), 9007199254740993ULL);

    EXPECT_EQ(writes.size(), std::size_t{ 4 });
}

TEST_CASE(ModbusValueIoQueuesAFloatWriteForAFloatRegister)
{
    ModbusDeviceLayout layout = MakeLayout();
    const auto writes = modbus_values::Apply(layout, "Holding Registers\nGain: 25e-1\n");

    EXPECT_EQ(writes.size(), std::size_t{ 1 });
    EXPECT_TRUE(writes.size() == 1 && std::holds_alternative<ModbusFloatWrite>(writes[0]));
    EXPECT_TRUE(layout.holding[1]->m_Value.Float() > 2.49f && layout.holding[1]->m_Value.Float() < 2.51f);
}

TEST_CASE(ModbusValueIoQueuesNothingForAnUnchangedValue)
{
    ModbusDeviceLayout layout = MakeLayout();
    layout.holding[0]->m_Value.SetInteger(7);

    EXPECT_TRUE(modbus_values::Apply(layout, "Holding Registers\nSetpoint: 7\n").empty());
}

TEST_CASE(ModbusValueIoIgnoresReadOnlyTables)
{
    /* Input status and input registers are read-only on the wire, so a file
       naming them must not produce a write. */
    ModbusDeviceLayout layout = MakeLayout();
    const auto writes = modbus_values::Apply(layout, "Input Registers\nReading: 99\n");

    EXPECT_TRUE(writes.empty());
    EXPECT_EQ(layout.input[0]->m_Value.Integer(), 0ULL);
}

TEST_CASE(ModbusValueIoSurvivesMalformedLines)
{
    /* std::stoull threw std::invalid_argument out of the import on any of
       these, losing the whole file. */
    ModbusDeviceLayout layout = MakeLayout();
    layout.holding[0]->m_Value.SetInteger(7);
    layout.coils[0]->m_Value.SetInteger(1);
    EXPECT_TRUE(modbus_values::Apply(layout, "Coils\nRelay1: notfalse\nHolding Registers\n"
        "Setpoint: nope\nSetpoint: 65536\nSetpoint: 10 junk\n").empty());
    EXPECT_EQ(layout.holding[0]->m_Value.Integer(), 7ULL);
    EXPECT_EQ(layout.coils[0]->m_Value.Integer(), 1ULL);
    const auto writes = modbus_values::Apply(layout,
        "Holding Registers\n"
        "Setpoint: not-a-number\n"
        "no colon here\n"
        "Unknown Register: 5\n"
        "Setpoint: 11\n");

    EXPECT_EQ(writes.size(), std::size_t{ 1 });
    EXPECT_EQ(layout.holding[0]->m_Value.Integer(), 11ULL);
}

TEST_CASE(ModbusValueIoParsesDoubleAndLegacySignedBits)
{
    ModbusDeviceLayout layout;
    layout.holding.push_back(MakeItem("Ratio", MBT_DOUBLE));
    layout.holding.push_back(MakeItem("Signed", MBT_I16));
    const auto writes = modbus_values::Apply(layout, "Holding Registers\nRatio: 125e-2\nSigned: -2\n");
    ASSERT_EQ(writes.size(), std::size_t{ 2 });
    EXPECT_TRUE(std::holds_alternative<ModbusDoubleWrite>(writes[0]));
    EXPECT_EQ(layout.holding[0]->m_Value.Double(), 1.25);
    EXPECT_EQ(layout.holding[1]->m_Value.Integer(), 65534ULL);
    EXPECT_TRUE(modbus_values::Apply(layout, "Holding Registers\nSigned: 65534\n").empty());
}

TEST_CASE(ModbusValueIoAcceptsCarriageReturnLineEndings)
{
    /* An exported file that has been through a Windows editor comes back with
       \r\n; the heading comparison then failed and nothing was imported. */
    ModbusDeviceLayout layout = MakeLayout();
    const auto writes = modbus_values::Apply(layout, "Holding Registers\r\nSetpoint: 33\r\n");

    EXPECT_EQ(writes.size(), std::size_t{ 1 });
    EXPECT_EQ(layout.holding[0]->m_Value.Integer(), 33ULL);
}

TEST_CASE(ModbusValueIoReadsOnlyTheSuppliedView)
{
    ModbusDeviceLayout layout = MakeLayout();
    constexpr std::string_view dump = "Holding Registers\nSetpoint: 1234";
    const auto writes = modbus_values::Apply(layout, dump.substr(0, dump.size() - 2));

    EXPECT_EQ(writes.size(), std::size_t{ 1 });
    EXPECT_EQ(layout.holding[0]->m_Value.Integer(), 12ULL);
}

TEST_CASE(ModbusValueIoClearResetsEveryTable)
{
    ModbusDeviceLayout layout = MakeLayout();
    layout.coils[0]->m_Value.SetInteger(1);
    layout.holding[1]->m_Value.SetFloat(3.5f);
    layout.input[0]->m_Value.SetInteger(9);

    modbus_values::Clear(layout);

    EXPECT_EQ(layout.coils[0]->m_Value.Integer(), 0ULL);
    EXPECT_EQ(layout.holding[1]->m_Value.Float(), 0.0f);
    EXPECT_EQ(layout.input[0]->m_Value.Integer(), 0ULL);
}
