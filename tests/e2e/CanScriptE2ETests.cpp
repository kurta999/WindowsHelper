// End-to-end tests for the CAN scripting language.
//
// CanScriptHandler runs user-authored scripts against real hardware, so a
// mistake here is a wrong frame on a real bus. The tests drive the real
// interpreter on its own thread, through the real CanEntryHandler, the real
// CanSerialPort and the STM32 wire codec, onto a simulated bus. What the
// assertions look at is the bytes that arrived on that bus and the log the
// script panel would show.
//
// Only the panel is stood in for: it is a wxWidgets grid in the application,
// and what matters about it here is what the script wrote to it.

#include "support/CanBusSimulator.hpp"
#include "support/SerialLinkSupervisor.hpp"
#include "support/TestLoaders.hpp"

#include "platform/SystemClock.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace e2e;

namespace
{
constexpr std::uint32_t ENGINE_FRAME_ID = 0x100;
constexpr std::uint32_t STATUS_FRAME_ID = 0x200;
constexpr std::uint32_t SHORT_FRAME_ID = 0x300;

constexpr auto SCRIPT_TIMEOUT = std::chrono::seconds(10);

// !\brief Stands in for CanScriptPanel, keeping what the script reported.
class RecordingResultPanel final : public ICanResultPanel
{
public:
    void AddToLog(std::string str) override
    {
        std::scoped_lock lock(m_mutex);
        m_log += str;
    }

    void OnTxFrameUpdated(std::uint32_t frame_id, std::span<const std::uint8_t> data) override
    {
        std::scoped_lock lock(m_mutex);
        m_updates.push_back({ frame_id, std::vector<std::uint8_t>(data.begin(), data.end()) });
    }

    [[nodiscard]] std::string Log() const
    {
        std::scoped_lock lock(m_mutex);
        return m_log;
    }

    [[nodiscard]] bool LogContains(std::string_view needle) const
    {
        std::scoped_lock lock(m_mutex);
        return m_log.find(needle) != std::string::npos;
    }

    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> Updates() const
    {
        std::scoped_lock lock(m_mutex);
        return m_updates;
    }

    void Clear()
    {
        std::scoped_lock lock(m_mutex);
        m_log.clear();
        m_updates.clear();
    }

private:
    mutable std::mutex m_mutex;
    std::string m_log;
    std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> m_updates;
};

class CanScriptE2ETest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        // Two frames with named bitfields, plus one whose declared size is
        // shorter than the eight byte staging buffer.
        mapping_loader.AddFrame(ENGINE_FRAME_ID, "EngineFrame", 8, {
            { 0, 16, CBT_UI16, "speed" },
            { 16, 8, CBT_UI8, "gear" },
        });
        mapping_loader.AddFrame(STATUS_FRAME_ID, "StatusFrame", 8, {
            { 0, 8, CBT_UI8, "status" },
        });
        mapping_loader.AddFrame(SHORT_FRAME_ID, "ShortFrame", 3, {
            { 0, 8, CBT_UI8, "flags" },
        });

        entry_loader.Add(ENGINE_FRAME_ID, std::vector<std::uint8_t>(8, 0));
        entry_loader.Add(STATUS_FRAME_ID, std::vector<std::uint8_t>(8, 0));
        entry_loader.Add(SHORT_FRAME_ID, std::vector<std::uint8_t>(8, 0));

        bus = std::make_unique<CanBusSimulator>(CanWire::Stm32);
        server = std::make_unique<TcpWireServer>(*bus);

        port = std::make_unique<CanSerialPort>();
        port->SetDeviceType(CanDeviceType::STM32);
        port->SetTcp(true);
        port->SetTcpIp("127.0.0.1");
        port->SetTcpPort(server->Port());
        port->SetEnabled(true);
        port->Init();
        supervisor = std::make_unique<SerialLinkSupervisor>(*port);
        ASSERT_TRUE(WaitUntil([this]() { return server->IsConnected() && port->IsOpen(); }))
            << "the CAN transport never connected";

        can_handler = std::make_unique<CanEntryHandler>(entry_loader, rx_loader, mapping_loader,
            *port, clock);
        can_handler->Init();
        script = std::make_unique<CanScriptHandler>(panel, *can_handler);
    }

    void TearDown() override
    {
        script.reset();
        can_handler.reset();
        if(port)
            port->DeInitInternal();
        supervisor.reset();
        port.reset();
        server.reset();
        bus.reset();
    }

    // !\brief Runs a script and waits for the interpreter to report it finished.
    [[nodiscard]] bool Run(const std::string& source,
        std::chrono::milliseconds timeout = SCRIPT_TIMEOUT)
    {
        script->RunScript(source);
        return WaitUntil([this]() { return panel.LogContains("Script finished"); }, timeout);
    }

    // !\brief Every frame the host put on the simulated bus.
    [[nodiscard]] std::vector<SimulatedCanFrame> BusFrames() const { return bus->ReceivedFrames(); }

    [[nodiscard]] bool WaitForBusFrames(std::size_t count)
    {
        return WaitUntil([this, count]() { return bus->ReceivedFrameCount() >= count; });
    }

    std::unique_ptr<CanBusSimulator> bus;
    std::unique_ptr<TcpWireServer> server;
    std::unique_ptr<CanSerialPort> port;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
    std::unique_ptr<CanEntryHandler> can_handler;
    std::unique_ptr<CanScriptHandler> script;
    RecordingResultPanel panel;
    InMemoryCanEntryLoader entry_loader;
    InMemoryCanRxEntryLoader rx_loader;
    InMemoryCanMappingLoader mapping_loader;
    SystemClock clock;
};
}

/* --- Building and sending a frame --- */

TEST_F(CanScriptE2ETest, SetFrameFieldEncodesTheNamedBitfieldAndSendFramePutsItOnTheBus)
{
    // Field values are read as hexadecimal: "1234" is 0x1234, and bit offset 0
    // is the most significant bit of the first payload byte.
    ASSERT_TRUE(Run("SetFrameField speed 1234\nSendFrame EngineFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].id, ENGINE_FRAME_ID);
    EXPECT_EQ(frames[0].data, (std::vector<std::uint8_t>{ 0x12, 0x34, 0, 0, 0, 0, 0, 0 }));
    EXPECT_TRUE(panel.LogContains("SetFrameField speed (FrameID: 100"));
    EXPECT_TRUE(panel.LogContains("SendFrame EngineFrame (FrameID: 100"));
}

TEST_F(CanScriptE2ETest, SeveralFieldsOfTheSameFrameAccumulateIntoOnePayload)
{
    ASSERT_TRUE(Run("SetFrameField speed ABCD\nSetFrameField gear 7\nSendFrame EngineFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].data, (std::vector<std::uint8_t>{ 0xAB, 0xCD, 0x07, 0, 0, 0, 0, 0 }))
        << "the second field must not clear the first";

    // The staged payload is pushed back to the panel so the sender grid shows it.
    const auto updates = panel.Updates();
    ASSERT_EQ(updates.size(), 2u);
    EXPECT_EQ(updates.back().first, ENGINE_FRAME_ID);
    EXPECT_EQ(updates.back().second, (std::vector<std::uint8_t>{ 0xAB, 0xCD, 0x07, 0, 0, 0, 0, 0 }));
}

TEST_F(CanScriptE2ETest, TheStagedPayloadAlsoLandsOnTheTransmitEntry)
{
    ASSERT_TRUE(Run("SetFrameField speed 00FF\n"));

    auto entry = can_handler->FindTxCanEntryByFrame(ENGINE_FRAME_ID);
    ASSERT_TRUE(entry.has_value()) << "the script should update the transmit list entry";
    EXPECT_EQ(entry->get().data, (std::vector<std::uint8_t>{ 0x00, 0xFF, 0, 0, 0, 0, 0, 0 }));
}

TEST_F(CanScriptE2ETest, AFrameIsTruncatedToTheSizeItsMappingDeclares)
{
    ASSERT_TRUE(Run("SetFrameField flags AA\nSendFrame ShortFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].data.size(), 3u) << "ShortFrame is declared as three bytes";
    EXPECT_EQ(frames[0].data, (std::vector<std::uint8_t>{ 0xAA, 0, 0 }));
}

TEST_F(CanScriptE2ETest, SetFrameFieldRawSendsThePayloadItWasGivenVerbatim)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status 0x1122334455667788\nSendFrame StatusFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].id, STATUS_FRAME_ID);
    EXPECT_EQ(frames[0].data,
        (std::vector<std::uint8_t>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 }));
}

TEST_F(CanScriptE2ETest, AnOddLengthRawPayloadIsPaddedRatherThanRejected)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status ABC\nSendFrame StatusFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].data, (std::vector<std::uint8_t>{ 0xAB, 0xC0, 0, 0, 0, 0, 0, 0 }));
}

/* --- Waiting for an answer --- */

TEST_F(CanScriptE2ETest, WaitForFrameAcceptsTheFrameItWasToldToExpect)
{
    const std::vector<std::uint8_t> expected{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };

    script->RunScript("SetFrameFieldRaw status 1122334455667788\nWaitForFrame status 5000\n");
    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("WaitForFrame START"); }))
        << panel.Log();

    bus->InjectFrame(STATUS_FRAME_ID, expected);

    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("Script finished"); }, SCRIPT_TIMEOUT))
        << panel.Log();
    EXPECT_TRUE(panel.LogContains("WaitForFrame OK status")) << panel.Log();
}

TEST_F(CanScriptE2ETest, WaitForFrameReportsAPayloadThatDoesNotMatch)
{
    script->RunScript("SetFrameFieldRaw status 1122334455667788\nWaitForFrame status 5000\n");
    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("WaitForFrame START"); }))
        << panel.Log();

    bus->InjectFrame(STATUS_FRAME_ID, std::vector<std::uint8_t>{ 0xDE, 0xAD, 0, 0, 0, 0, 0, 0 });

    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("Script finished"); }, SCRIPT_TIMEOUT))
        << panel.Log();
    EXPECT_TRUE(panel.LogContains("WaitForFrame INVALID DATA")) << panel.Log();
    EXPECT_TRUE(panel.LogContains("Expected: 11 22 33 44 55 66 77 88")) << panel.Log();
}

TEST_F(CanScriptE2ETest, WaitForFrameGivesUpWhenNothingArrives)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status 1122334455667788\nWaitForFrame status 300\n"));
    EXPECT_TRUE(panel.LogContains("WaitForFrame FAILED with timeout status")) << panel.Log();
}

TEST_F(CanScriptE2ETest, AFrameOnAnotherIdentifierDoesNotSatisfyTheWait)
{
    script->RunScript("SetFrameFieldRaw status 1122334455667788\nWaitForFrame status 700\n");
    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("WaitForFrame START"); }))
        << panel.Log();

    bus->InjectFrame(ENGINE_FRAME_ID,
        std::vector<std::uint8_t>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 });

    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("Script finished"); }, SCRIPT_TIMEOUT))
        << panel.Log();
    EXPECT_TRUE(panel.LogContains("WaitForFrame FAILED with timeout")) << panel.Log();
}

TEST_F(CanScriptE2ETest, ANonNumericTimeoutIsRejectedWithoutWaiting)
{
    const auto started = std::chrono::steady_clock::now();
    ASSERT_TRUE(Run("WaitForFrame status soon\n"));
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(3));
    EXPECT_FALSE(panel.LogContains("WaitForFrame START")) << panel.Log();
}

/* --- Sleeping and aborting --- */

TEST_F(CanScriptE2ETest, SleepWaitsForTheTimeItWasGiven)
{
    const auto started = std::chrono::steady_clock::now();
    ASSERT_TRUE(Run("Sleep 300\n"));
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_GE(elapsed, std::chrono::milliseconds(250));
    EXPECT_TRUE(panel.LogContains("Wait 300 ms... OK")) << panel.Log();
}

TEST_F(CanScriptE2ETest, AnAbortEndsTheScriptWithoutRunningTheRestOfIt)
{
    script->RunScript("Sleep 30000\nSetFrameField speed FFFF\nSendFrame EngineFrame\n");
    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("Wait 30000 ms..."); })) << panel.Log();

    const auto started = std::chrono::steady_clock::now();
    script->AbortRunningScript();

    ASSERT_TRUE(WaitUntil([this]() { return panel.LogContains("Script finished"); }, SCRIPT_TIMEOUT))
        << panel.Log();
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5))
        << "aborting must not wait the sleep out";
    EXPECT_TRUE(panel.LogContains("Aborted")) << panel.Log();
    EXPECT_TRUE(panel.LogContains("Script finished by abort")) << panel.Log();

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty()) << "the lines after the abort point must not run";
}

TEST_F(CanScriptE2ETest, AScriptCanBeRunAgainAfterOneFinished)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status 0102030405060708\nSendFrame StatusFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    panel.Clear();
    ASSERT_TRUE(Run("SetFrameFieldRaw status 0807060504030201\nSendFrame StatusFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(2)) << panel.Log();

    const auto frames = BusFrames();
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[1].data,
        (std::vector<std::uint8_t>{ 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01 }));
}

/* --- Malformed scripts --- */

TEST_F(CanScriptE2ETest, CommentsAndBlankLinesAreSkipped)
{
    ASSERT_TRUE(Run("# this frame is the interesting one\n"
                    "\n"
                    "SetFrameField speed 0055\n"
                    "\n"
                    "# and now send it\n"
                    "SendFrame EngineFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    EXPECT_FALSE(panel.LogContains("Unknown script function name")) << panel.Log();
    EXPECT_EQ(BusFrames().front().data, (std::vector<std::uint8_t>{ 0x00, 0x55, 0, 0, 0, 0, 0, 0 }));
}

TEST_F(CanScriptE2ETest, AnUnknownFunctionIsReportedAndTheScriptCarriesOn)
{
    ASSERT_TRUE(Run("Frobnicate speed 1\nSetFrameField speed 0011\nSendFrame EngineFrame\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    EXPECT_TRUE(panel.LogContains("Unknown script function name: Frobnicate")) << panel.Log();
    EXPECT_EQ(BusFrames().front().data, (std::vector<std::uint8_t>{ 0x00, 0x11, 0, 0, 0, 0, 0, 0 }));
}

TEST_F(CanScriptE2ETest, AWrongOperandCountSendsNothing)
{
    ASSERT_TRUE(Run("SetFrameField speed\n"
                    "SetFrameField speed 1 2\n"
                    "SendFrame\n"
                    "SendFrame EngineFrame extra\n"
                    "Sleep\n"
                    "WaitForFrame status\n"));

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty()) << "a malformed line put a frame on the bus anyway";
}

TEST_F(CanScriptE2ETest, AnUnknownFieldNameSendsNothing)
{
    ASSERT_TRUE(Run("SetFrameField torque 1234\nSendFrame EngineFrame\n"));

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty())
        << "SendFrame must not transmit a frame that was never staged";
    EXPECT_TRUE(panel.LogContains("SetFrameField or SetFrameFieldRaw wasn't called before SendFrame"))
        << panel.Log();
}

TEST_F(CanScriptE2ETest, AnUnknownFrameNameSendsNothing)
{
    ASSERT_TRUE(Run("SetFrameField speed 1234\nSendFrame GearboxFrame\n"));

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty());
    EXPECT_TRUE(panel.LogContains("SendFrame GearboxFrame failed (FrameID not found)")) << panel.Log();
}

TEST_F(CanScriptE2ETest, ARawPayloadThatIsNotHexIsRefused)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status ZZZZ\nSendFrame StatusFrame\n"));

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty()) << "a payload that is not hex must never reach the bus";
}

TEST_F(CanScriptE2ETest, ARawPayloadLongerThanAFrameIsRefused)
{
    ASSERT_TRUE(Run("SetFrameFieldRaw status 112233445566778899\nSendFrame StatusFrame\n"));

    std::this_thread::sleep_for(200ms);
    EXPECT_TRUE(BusFrames().empty()) << "more than eight bytes cannot fit in a CAN frame";
}

TEST_F(CanScriptE2ETest, ScriptLinesWithWindowsLineEndingsAreUnderstood)
{
    ASSERT_TRUE(Run("SetFrameField speed 00AA\r\nSendFrame EngineFrame\r\n"));
    ASSERT_TRUE(WaitForBusFrames(1)) << panel.Log();

    EXPECT_FALSE(panel.LogContains("Unknown script function name")) << panel.Log();
    EXPECT_EQ(BusFrames().front().data, (std::vector<std::uint8_t>{ 0x00, 0xAA, 0, 0, 0, 0, 0, 0 }));
}
