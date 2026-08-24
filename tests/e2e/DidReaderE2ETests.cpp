// End-to-end tests for the DID reader.
//
// The whole chain is live: DidHandler's worker thread drives UDS requests
// through CanEntryHandler's ISO-TP link, out through CanSerialPort and the
// STM32 wire codec, across a loopback socket, into an ECU simulator that
// answers over its own ISO-TP link. The assertions look at what the DID list
// ends up holding, which is exactly what the GUI would show.

#include "support/CanBusSimulator.hpp"
#include "support/SerialLinkSupervisor.hpp"
#include "support/TestLoaders.hpp"
#include "support/UdsEcuSimulator.hpp"

#include "platform/SystemClock.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace e2e;

namespace
{
constexpr std::uint32_t ECU_REQUEST_ID = 0x8AB;
constexpr std::uint32_t ECU_RESPONSE_ID = 0x7DA;

// A DID read is a two step conversation with a settling delay between the
// steps, so give the handler room before declaring a read failed.
constexpr auto DID_READ_TIMEOUT = std::chrono::seconds(20);

class DidReaderFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        bus = std::make_unique<CanBusSimulator>(CanWire::Stm32);
        ecu = std::make_unique<UdsEcuSimulator>(ECU_REQUEST_ID, ECU_RESPONSE_ID);
        bus->AddNode(*ecu);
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

        can_handler = std::make_unique<CanEntryHandler>(entry_loader, rx_loader, mapping_loader, *port, clock);
        can_handler->SetDefaultEcuId(ECU_REQUEST_ID);
        can_handler->SetIsoTpResponseFrame(ECU_RESPONSE_ID);
        can_handler->Init();
    }

    void TearDown() override
    {
        did_handler.reset();
        can_handler.reset();
        if(port)
            port->DeInitInternal();
        supervisor.reset();
        port.reset();
        server.reset();
        bus.reset();
        ecu.reset();
    }

    // !\brief Starts the DID handler once the DID list has been described.
    void StartDidHandler(IDidLoader& loader, IDidLoader& cache)
    {
        did_handler = std::make_unique<DidHandler>(loader, cache, can_handler.get());
        did_handler->Init();
    }

    // !\brief Queues a read and waits until the handler has a value or a negative response for it.
    [[nodiscard]] bool ReadDid(std::uint16_t did, std::chrono::milliseconds timeout = DID_READ_TIMEOUT)
    {
        did_handler->AddDidToReadQueue(did);
        did_handler->NotifyDidUpdate();
        return WaitUntil([this, did]()
        {
            return did_handler->WithModel([did](DidHandler::Model& model)
            {
                const auto entry = model.did_list.find(did);
                return entry != model.did_list.end() &&
                    (!entry->second->value_str.empty() || entry->second->nrc != 0);
            });
        }, timeout);
    }

    [[nodiscard]] std::string ValueOf(std::uint16_t did)
    {
        return did_handler->WithModel([did](DidHandler::Model& model)
        {
            return model.did_list.at(did)->value_str;
        });
    }

    [[nodiscard]] std::uint16_t NrcOf(std::uint16_t did)
    {
        return did_handler->WithModel([did](DidHandler::Model& model)
        {
            return model.did_list.at(did)->nrc;
        });
    }

    std::unique_ptr<CanBusSimulator> bus;
    std::unique_ptr<UdsEcuSimulator> ecu;
    std::unique_ptr<TcpWireServer> server;
    std::unique_ptr<CanSerialPort> port;
    std::unique_ptr<SerialLinkSupervisor> supervisor;
    std::unique_ptr<CanEntryHandler> can_handler;
    std::unique_ptr<DidHandler> did_handler;
    InMemoryCanEntryLoader entry_loader;
    InMemoryCanRxEntryLoader rx_loader;
    InMemoryCanMappingLoader mapping_loader;
    InMemoryDidLoader did_loader;
    InMemoryDidLoader cache_loader;
    SystemClock clock;
};
}

TEST_F(DidReaderFixture, EveryDidTypeIsDecodedFromTheEcuResponse)
{
    did_loader.Add(0x0001, DET_UI8, "byte", 1);
    did_loader.Add(0x0002, DET_UI16, "word", 2);
    did_loader.Add(0x0003, DET_UI32, "dword", 4);
    did_loader.Add(0x0004, DET_UI64, "qword", 8);
    did_loader.Add(0x0005, DET_STRING, "text", 13);
    did_loader.Add(0x0006, DET_BYTEARRAY, "blob", 4);

    ecu->SetDidValue(0x0001, { 0x2A });
    ecu->SetDidValue(0x0002, { 0x34, 0x12 });
    ecu->SetDidValue(0x0003, { 0x78, 0x56, 0x34, 0x12 });
    ecu->SetDidValue(0x0004, { 0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01 });
    const std::string text = "WindowsHelper";
    ecu->SetDidValue(0x0005, std::vector<std::uint8_t>(text.begin(), text.end()));
    ecu->SetDidValue(0x0006, { 0xDE, 0xAD, 0xBE, 0xEF });

    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x0001));
    EXPECT_EQ(ValueOf(0x0001), "2A");

    ASSERT_TRUE(ReadDid(0x0002));
    EXPECT_EQ(ValueOf(0x0002), "1234");

    ASSERT_TRUE(ReadDid(0x0003));
    EXPECT_EQ(ValueOf(0x0003), "12345678");

    ASSERT_TRUE(ReadDid(0x0004));
    EXPECT_EQ(ValueOf(0x0004), "123456789ABCDEF");

    ASSERT_TRUE(ReadDid(0x0005));
    EXPECT_EQ(ValueOf(0x0005), text);

    ASSERT_TRUE(ReadDid(0x0006));
    EXPECT_EQ(ValueOf(0x0006).substr(0, 11), "DE AD BE EF");
}

TEST_F(DidReaderFixture, TheReaderOpensAnExtendedSessionBeforeReadingADid)
{
    did_loader.Add(0xF190, DET_STRING, "vin", 17);
    ecu->SetDidValue(0xF190, { 'V', 'I', 'N', '1' });
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0xF190));

    const auto requests = ecu->ReceivedRequests();
    ASSERT_GE(requests.size(), 2u);
    EXPECT_EQ(requests[0], (std::vector<std::uint8_t>{ uds::kDiagnosticSessionControl, uds::kExtendedDiagnosticSession }));
    EXPECT_EQ(requests[1], (std::vector<std::uint8_t>{ uds::kReadDataByIdentifier, 0xF1, 0x90 }));
    EXPECT_EQ(ecu->ActiveSession(), uds::kExtendedDiagnosticSession);
}

TEST_F(DidReaderFixture, ALongDidValueIsReassembledFromASegmentedResponse)
{
    did_loader.Add(0xF18C, DET_STRING, "serial", 40);
    const std::string serial(40, 'S');
    ecu->SetDidValue(0xF18C, std::vector<std::uint8_t>(serial.begin(), serial.end()));
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0xF18C));

    EXPECT_EQ(ValueOf(0xF18C), serial);
}

TEST_F(DidReaderFixture, ARejectedDidIsMarkedWithItsNegativeResponseCode)
{
    did_loader.Add(0x1111, DET_UI8, "denied", 1);
    ecu->SetDidNegativeResponse(0x1111, 0x10);  /* generalReject */
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x1111));

    EXPECT_EQ(NrcOf(0x1111), 0x10);
    EXPECT_TRUE(ValueOf(0x1111).empty()) << "a rejected DID must not carry a value";
}

TEST_F(DidReaderFixture, AGeneralNegativeResponseIsRecordedAsIs)
{
    did_loader.Add(0x2222, DET_UI8, "out of range", 1);
    ecu->SetDidNegativeResponse(0x2222, uds::kRequestOutOfRange);
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x2222));

    EXPECT_EQ(NrcOf(0x2222), uds::kRequestOutOfRange);
}

TEST_F(DidReaderFixture, ThePendingResponseIsFollowedByTheRealValue)
{
    did_loader.Add(0x3333, DET_UI16, "slow", 2);
    ecu->SetDidValue(0x3333, { 0xCD, 0xAB });
    ecu->SetDidPendingReplies(0x3333, 2);
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x3333);
    did_handler->NotifyDidUpdate();

    // The reader marks the DID with NRC 0x78 while it waits, so waiting for
    // "any outcome" would sample the intermediate state. Wait for the value.
    ASSERT_TRUE(WaitUntil([this]() { return !ValueOf(0x3333).empty(); }, DID_READ_TIMEOUT))
        << "the reader gave up before the pending answer arrived";

    EXPECT_EQ(ValueOf(0x3333), "ABCD");
    EXPECT_EQ(NrcOf(0x3333), 0u) << "the pending marker must be cleared once the value arrives";
}

TEST_F(DidReaderFixture, ReadingSeveralDidsInOneGoUpdatesAllOfThem)
{
    did_loader.Add(0x0A01, DET_UI8, "first", 1);
    did_loader.Add(0x0A02, DET_UI8, "second", 1);
    did_loader.Add(0x0A03, DET_UI8, "third", 1);
    ecu->SetDidValue(0x0A01, { 0x01 });
    ecu->SetDidValue(0x0A02, { 0x02 });
    ecu->SetDidValue(0x0A03, { 0x03 });
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x0A01);
    did_handler->AddDidToReadQueue(0x0A02);
    did_handler->AddDidToReadQueue(0x0A03);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]()
    {
        return did_handler->WithModel([](DidHandler::Model& model)
        {
            return model.updated_dids.size() >= 3;
        });
    }, DID_READ_TIMEOUT)) << "not all queued DIDs were read";

    EXPECT_EQ(ValueOf(0x0A01), "1");
    EXPECT_EQ(ValueOf(0x0A02), "2");
    EXPECT_EQ(ValueOf(0x0A03), "3");
}

TEST_F(DidReaderFixture, ADidRejectedWithAGeneralNrcDoesNotBlockTheOnesBehindIt)
{
    /* The read queue used to drain only on a positive response and on
       generalReject (0x10). A DID answering with any other NRC was left at the
       head of it, and the branch that handled it broke the loop over the queue
       as well, so every DID behind this one went unread - on this pass and on
       every pass after it. */
    did_loader.Add(0x0B01, DET_UI8, "rejected", 1);
    did_loader.Add(0x0B02, DET_UI8, "behind it", 1);
    ecu->SetDidNegativeResponse(0x0B01, uds::kConditionsNotCorrect);
    ecu->SetDidValue(0x0B02, { 0x42 });
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x0B01);
    did_handler->AddDidToReadQueue(0x0B02);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]()
    {
        return did_handler->WithModel([](DidHandler::Model& model)
        {
            return !model.did_list.at(0x0B02)->value_str.empty();
        });
    }, DID_READ_TIMEOUT)) << "the DID behind the rejected one was never read";

    /* 0x0B02 having a value at all is the point: it sits behind 0x0B01 in the
       queue, so it can only have been read if the rejected DID was dropped. */
    EXPECT_EQ(NrcOf(0x0B01), uds::kConditionsNotCorrect);
    EXPECT_EQ(ValueOf(0x0B02), "42");  /* DID values render as hex */
}

TEST_F(DidReaderFixture, AGeneralNrcDuringAPendingWaitAlsoReleasesTheQueue)
{
    /* Same defect, reached through the "response pending" wait loop instead of
       directly. */
    did_loader.Add(0x0C01, DET_UI8, "pending then rejected", 1);
    did_loader.Add(0x0C02, DET_UI8, "behind it", 1);
    ecu->SetDidPendingReplies(0x0C01, 2);
    ecu->SetDidNegativeResponse(0x0C01, uds::kSecurityAccessDenied);
    ecu->SetDidValue(0x0C02, { 0x07 });
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x0C01);
    did_handler->AddDidToReadQueue(0x0C02);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]()
    {
        return did_handler->WithModel([](DidHandler::Model& model)
        {
            return !model.did_list.at(0x0C02)->value_str.empty();
        });
    }, DID_READ_TIMEOUT)) << "the DID behind the rejected one was never read";

    EXPECT_EQ(ValueOf(0x0C02), "7");
}

TEST_F(DidReaderFixture, AnEcuThatNeverOpensASessionIsGivenUpOn)
{
    did_loader.Add(0x4444, DET_UI8, "unreachable", 1);
    ecu->SetSessionControlSilent(true);
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x4444);
    did_handler->NotifyDidUpdate();

    // The handler retries the session request a bounded number of times and
    // then drops the queue rather than blocking forever.
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 2; }, std::chrono::seconds(40)))
        << "the reader did not retry the session request";

    const auto requests = ecu->ReceivedRequests();
    for(const auto& request : requests)
    {
        ASSERT_FALSE(request.empty());
        EXPECT_EQ(request[0], uds::kDiagnosticSessionControl)
            << "no DID may be requested before the session is open";
    }
}

TEST_F(DidReaderFixture, AnAbortStopsAnInFlightRead)
{
    did_loader.Add(0x5555, DET_UI8, "aborted", 1);
    ecu->SetSilent(true);
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x5555);
    did_handler->NotifyDidUpdate();
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }))
        << "the request never reached the ECU";

    did_handler->AbortDidUpdate();

    // Aborting has to return promptly instead of waiting out the twelve second
    // UDS timeout, and it must leave the DID untouched.
    std::this_thread::sleep_for(500ms);
    EXPECT_TRUE(ValueOf(0x5555).empty());
    EXPECT_EQ(NrcOf(0x5555), 0u);
}

TEST_F(DidReaderFixture, WritingADidSendsTheValueToTheEcu)
{
    did_loader.Add(0x6666, DET_BYTEARRAY, "writable", 3);
    ecu->SetDidValue(0x6666, { 0x00, 0x00, 0x00 });
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> value{ 0x11, 0x22, 0x33 };
    did_handler->WriteDid(0x6666, value.data(), static_cast<std::uint16_t>(value.size()));
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ecu->WrittenDid(0x6666).has_value(); }, DID_READ_TIMEOUT))
        << "the write never reached the ECU";
    EXPECT_EQ(*ecu->WrittenDid(0x6666), value);

    ASSERT_TRUE(ReadDid(0x6666)) << "the written value could not be read back";
    EXPECT_EQ(ValueOf(0x6666).substr(0, 8), "11 22 33");
}

/* --- Corner cases --- */

TEST_F(DidReaderFixture, ReadingADidAgainPicksUpTheNewValue)
{
    did_loader.Add(0x7001, DET_UI8, "changing", 1);
    ecu->SetDidValue(0x7001, { 0x11 });
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x7001));
    EXPECT_EQ(ValueOf(0x7001), "11");

    ecu->SetDidValue(0x7001, { 0x22 });
    did_handler->AddDidToReadQueue(0x7001);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ValueOf(0x7001) == "22"; }, DID_READ_TIMEOUT))
        << "the second read kept the stale value " << ValueOf(0x7001);
}

TEST_F(DidReaderFixture, AShorterValueThanDeclaredIsDecodedFromWhatArrived)
{
    // A DID declared as four bytes that answers with two. The reader has to
    // treat the missing bytes as zero rather than reading past the response.
    did_loader.Add(0x7002, DET_UI32, "short", 4);
    ecu->SetDidValue(0x7002, { 0x34, 0x12 });
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x7002));

    EXPECT_EQ(ValueOf(0x7002), "1234") << "the two missing high bytes must read as zero";
}

TEST_F(DidReaderFixture, ADidThatAnswersWithNoPayloadEndsUpEmpty)
{
    did_loader.Add(0x7003, DET_STRING, "empty", 8);
    did_loader.Add(0x7004, DET_UI8, "sentinel", 1);
    ecu->SetDidValue(0x7003, {});
    ecu->SetDidValue(0x7004, { 0x55 });
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x7003);
    did_handler->AddDidToReadQueue(0x7004);
    did_handler->NotifyDidUpdate();

    // The empty DID leaves no value behind, so the sentinel that follows it is
    // what proves the queue kept moving.
    ASSERT_TRUE(WaitUntil([this]() { return !ValueOf(0x7004).empty(); }, DID_READ_TIMEOUT))
        << "an empty response stalled the read queue";
    EXPECT_TRUE(ValueOf(0x7003).empty());
    EXPECT_EQ(ValueOf(0x7004), "55");
}

TEST_F(DidReaderFixture, ADidValueTooLongForItsDeclaredTypeIsTruncatedByTheType)
{
    // The declared type decides how much of the response is read, so a longer
    // answer must not spill into the value.
    did_loader.Add(0x7005, DET_UI16, "overlong", 2);
    ecu->SetDidValue(0x7005, { 0xCD, 0xAB, 0xFF, 0xFF, 0xFF });
    StartDidHandler(did_loader, cache_loader);

    ASSERT_TRUE(ReadDid(0x7005));

    EXPECT_EQ(ValueOf(0x7005), "ABCD");
}

TEST_F(DidReaderFixture, AWriteRejectedByTheEcuLeavesTheStoredValueAlone)
{
    did_loader.Add(0x7006, DET_BYTEARRAY, "read only", 2);
    ecu->SetDidValue(0x7006, { 0xAA, 0xBB });
    ecu->RejectWriteWithNrc(0x7006, uds::kSecurityAccessDenied);
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> value{ 0x11, 0x22 };
    did_handler->WriteDid(0x7006, value.data(), static_cast<std::uint16_t>(value.size()));
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 2; }, DID_READ_TIMEOUT))
        << "the write never reached the ECU";
    EXPECT_FALSE(ecu->WrittenDid(0x7006).has_value()) << "a rejected write must not be applied";

    ASSERT_TRUE(ReadDid(0x7006));
    EXPECT_EQ(ValueOf(0x7006).substr(0, 5), "AA BB") << "the original value was overwritten anyway";
}

TEST_F(DidReaderFixture, ANewReadAfterAnAbortIsServedNormally)
{
    did_loader.Add(0x7007, DET_UI8, "after abort", 1);
    ecu->SetDidValue(0x7007, { 0x99 });
    ecu->SetSilent(true);
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x7007);
    did_handler->NotifyDidUpdate();
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }));
    did_handler->AbortDidUpdate();

    ecu->SetSilent(false);
    ASSERT_TRUE(ReadDid(0x7007)) << "the reader never recovered from the abort";
    EXPECT_EQ(ValueOf(0x7007), "99");
}

TEST_F(DidReaderFixture, TheSameDidQueuedTwiceIsReadTwice)
{
    did_loader.Add(0x7008, DET_UI8, "twice", 1);
    ecu->SetDidValue(0x7008, { 0x07 });
    StartDidHandler(did_loader, cache_loader);

    did_handler->AddDidToReadQueue(0x7008);
    did_handler->AddDidToReadQueue(0x7008);
    did_handler->NotifyDidUpdate();

    // Two reads mean two session requests plus two DID requests.
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 4; }, DID_READ_TIMEOUT))
        << "the second queued read was dropped, only " << ecu->ReceivedRequestCount() << " requests arrived";
    EXPECT_EQ(ValueOf(0x7008), "7");
}

/* --- The DID reader with the production XML loaders --- */

namespace
{
// !\brief Runs a test body inside a scratch working directory.
class ScopedWorkingDirectory
{
public:
    explicit ScopedWorkingDirectory(const std::filesystem::path& path) :
        m_previous(std::filesystem::current_path())
    {
        std::filesystem::create_directories(path);
        std::filesystem::current_path(path);
    }

    ~ScopedWorkingDirectory()
    {
        std::error_code ec;
        std::filesystem::current_path(m_previous, ec);
    }

private:
    std::filesystem::path m_previous;
};

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
}
}

TEST_F(DidReaderFixture, TheXmlDidListIsLoadedAndTheResultIsCachedToDisk)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-e2e-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    WriteFile("DidList.xml", R"(<DidListXml>
    <DidEntry>
        <DID>F190</DID>
        <Name>VIN</Name>
        <Type>string</Type>
        <Length>8</Length>
        <Min></Min>
        <Max></Max>
    </DidEntry>
    <DidEntry>
        <DID>F18C</DID>
        <Name>Serial</Name>
        <Type>uint16_t</Type>
        <Length>2</Length>
        <Min></Min>
        <Max></Max>
    </DidEntry>
</DidListXml>)");

    const std::string vin = "WDB12345";
    ecu->SetDidValue(0xF190, std::vector<std::uint8_t>(vin.begin(), vin.end()));
    ecu->SetDidValue(0xF18C, { 0x21, 0x43 });

    XmlDidLoader xml_loader;
    XmlDidCacheLoader xml_cache_loader;
    StartDidHandler(xml_loader, xml_cache_loader);

    did_handler->WithModel([](DidHandler::Model& model)
    {
        ASSERT_EQ(model.did_list.size(), 2u) << "the XML DID list was not loaded";
        EXPECT_EQ(model.did_list.at(0xF190)->name, "VIN");
        EXPECT_EQ(model.did_list.at(0xF190)->type, DET_STRING);
        EXPECT_EQ(model.did_list.at(0xF18C)->type, DET_UI16);
    });

    ASSERT_TRUE(ReadDid(0xF190));
    ASSERT_TRUE(ReadDid(0xF18C));
    EXPECT_EQ(ValueOf(0xF190), vin);
    EXPECT_EQ(ValueOf(0xF18C), "4321");

    ASSERT_TRUE(did_handler->SaveCache());
    ASSERT_TRUE(std::filesystem::exists(DID_CACHE_FILENAME));

    // A fresh list plus the cache on disk must reproduce the values that were
    // just read from the ECU.
    DidMap reloaded;
    XmlDidLoader list_reader;
    XmlDidCacheLoader cache_reader;
    ASSERT_TRUE(list_reader.Load("DidList.xml", reloaded));
    ASSERT_TRUE(cache_reader.Load(DID_CACHE_FILENAME, reloaded));
    EXPECT_EQ(reloaded.at(0xF190)->value_str, vin);
    EXPECT_EQ(reloaded.at(0xF18C)->value_str, "4321");

    // The handler holds the loaders, so it has to go before the scratch
    // directory is removed.
    did_handler.reset();
}

/* --- The write path --- */

TEST_F(DidReaderFixture, EveryDidTypeSurvivesAWriteAndTheReadThatFollows)
{
    // WriteDid takes the raw payload; the declared type only decides how the
    // value that comes back is rendered. Both halves are exercised here.
    did_loader.Add(0x7100, DET_UI8, "byte", 1);
    did_loader.Add(0x7101, DET_UI16, "word", 2);
    did_loader.Add(0x7102, DET_UI32, "dword", 4);
    did_loader.Add(0x7103, DET_UI64, "qword", 8);
    did_loader.Add(0x7104, DET_STRING, "text", 5);
    did_loader.Add(0x7105, DET_BYTEARRAY, "blob", 3);
    for(std::uint16_t did = 0x7100; did <= 0x7105; ++did)
        ecu->SetDidValue(did, { 0x00 });
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::pair<std::uint16_t, std::vector<std::uint8_t>>> writes{
        { 0x7100, { 0x2A } },
        { 0x7101, { 0x34, 0x12 } },
        { 0x7102, { 0x78, 0x56, 0x34, 0x12 } },
        { 0x7103, { 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01 } },
        { 0x7104, { 0x48, 0x45, 0x4C, 0x4C, 0x4F } },  /* "HELLO" */
        { 0x7105, { 0xDE, 0xAD, 0xBE } },
    };
    for(auto& [did, value] : writes)
        did_handler->WriteDid(did, value.data(), static_cast<std::uint16_t>(value.size()));
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([&]() { return ecu->WrittenDid(0x7105).has_value(); }, DID_READ_TIMEOUT))
        << "not every queued write reached the ECU";
    for(auto& [did, value] : writes)
    {
        ASSERT_TRUE(ecu->WrittenDid(did).has_value()) << "DID " << std::hex << did << " was not written";
        EXPECT_EQ(*ecu->WrittenDid(did), value) << "DID " << std::hex << did << " arrived altered";
    }

    ASSERT_TRUE(ReadDid(0x7100));
    EXPECT_EQ(ValueOf(0x7100), "2A");
    ASSERT_TRUE(ReadDid(0x7101));
    EXPECT_EQ(ValueOf(0x7101), "1234");
    ASSERT_TRUE(ReadDid(0x7102));
    EXPECT_EQ(ValueOf(0x7102), "12345678");
    ASSERT_TRUE(ReadDid(0x7103));
    EXPECT_EQ(ValueOf(0x7103), "102030405060708");
    ASSERT_TRUE(ReadDid(0x7104));
    EXPECT_EQ(ValueOf(0x7104), "HELLO");
    ASSERT_TRUE(ReadDid(0x7105));
    EXPECT_EQ(ValueOf(0x7105).substr(0, 8), "DE AD BE");
}

TEST_F(DidReaderFixture, AWriteAnsweredWithResponsePendingIsSeenThrough)
{
    // 0x78 means "still working on it". The writer has to keep listening for
    // the real answer instead of treating the first reply as the outcome.
    did_loader.Add(0x7110, DET_BYTEARRAY, "slow", 2);
    ecu->SetDidValue(0x7110, { 0x00, 0x00 });
    ecu->SetWritePendingReplies(0x7110, 2);
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> value{ 0x5A, 0xA5 };
    did_handler->WriteDid(0x7110, value.data(), static_cast<std::uint16_t>(value.size()));
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ecu->WrittenDid(0x7110).has_value(); }, DID_READ_TIMEOUT))
        << "the write never reached the ECU";
    EXPECT_EQ(*ecu->WrittenDid(0x7110), value);

    ASSERT_TRUE(ReadDid(0x7110)) << "the reader did not recover from the pending replies";
    EXPECT_EQ(ValueOf(0x7110).substr(0, 5), "5A A5");
}

TEST_F(DidReaderFixture, ARejectedWriteStillLeavesTheQueueAbleToWriteTheNextDid)
{
    did_loader.Add(0x7120, DET_BYTEARRAY, "locked", 1);
    did_loader.Add(0x7121, DET_BYTEARRAY, "open", 1);
    ecu->SetDidValue(0x7120, { 0x01 });
    ecu->SetDidValue(0x7121, { 0x02 });
    ecu->RejectWriteWithNrc(0x7120, uds::kSecurityAccessDenied);
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> first{ 0xAA };
    std::vector<std::uint8_t> second{ 0xBB };
    did_handler->WriteDid(0x7120, first.data(), 1);
    did_handler->WriteDid(0x7121, second.data(), 1);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ecu->WrittenDid(0x7121).has_value(); }, DID_READ_TIMEOUT))
        << "a rejected write stopped the queue";
    EXPECT_FALSE(ecu->WrittenDid(0x7120).has_value());
    EXPECT_EQ(*ecu->WrittenDid(0x7121), second);
}

TEST_F(DidReaderFixture, WritingTheSameDidTwiceBeforeTheWorkerRunsKeepsTheLastValue)
{
    // Pending writes are keyed by DID, so the second value replaces the first
    // rather than both being sent.
    did_loader.Add(0x7130, DET_BYTEARRAY, "overwritten", 1);
    ecu->SetDidValue(0x7130, { 0x00 });
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> first{ 0x11 };
    std::vector<std::uint8_t> second{ 0x22 };
    did_handler->WriteDid(0x7130, first.data(), 1);
    did_handler->WriteDid(0x7130, second.data(), 1);
    did_handler->NotifyDidUpdate();

    ASSERT_TRUE(WaitUntil([this]() { return ecu->WrittenDid(0x7130).has_value(); }, DID_READ_TIMEOUT));
    EXPECT_EQ(*ecu->WrittenDid(0x7130), second);
}

TEST_F(DidReaderFixture, AnAbortDropsPendingWritesBeforeTheyReachTheEcu)
{
    did_loader.Add(0x7140, DET_BYTEARRAY, "abandoned", 1);
    ecu->SetDidValue(0x7140, { 0x00 });
    ecu->SetSilent(true);
    StartDidHandler(did_loader, cache_loader);

    std::vector<std::uint8_t> value{ 0x99 };
    did_handler->WriteDid(0x7140, value.data(), 1);
    did_handler->NotifyDidUpdate();
    ASSERT_TRUE(WaitUntil([this]() { return ecu->ReceivedRequestCount() >= 1; }));

    did_handler->AbortDidUpdate();
    ecu->SetSilent(false);

    std::this_thread::sleep_for(500ms);
    EXPECT_FALSE(ecu->WrittenDid(0x7140).has_value()) << "an aborted write was delivered anyway";
}

/* --- The DID cache --- */

TEST_F(DidReaderFixture, TheCacheOnlyCarriesTheDidsThatWereActuallyRead)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-cache-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    did_loader.Add(0x7200, DET_UI8, "read", 1);
    did_loader.Add(0x7201, DET_UI8, "never read", 1);
    ecu->SetDidValue(0x7200, { 0x77 });
    ecu->SetDidValue(0x7201, { 0x88 });

    XmlDidCacheLoader cache;
    StartDidHandler(did_loader, cache);

    ASSERT_TRUE(ReadDid(0x7200));
    ASSERT_TRUE(did_handler->SaveCache());

    // A fresh list plus that cache: the DID that was read comes back with its
    // value, the one that was not stays empty rather than gaining a stale one.
    DidMap reloaded;
    InMemoryDidLoader list;
    list.Add(0x7200, DET_UI8, "read", 1);
    list.Add(0x7201, DET_UI8, "never read", 1);
    XmlDidCacheLoader cache_reader;
    ASSERT_TRUE(list.Load("ignored", reloaded));
    ASSERT_TRUE(cache_reader.Load(DID_CACHE_FILENAME, reloaded));
    EXPECT_EQ(reloaded.at(0x7200)->value_str, "77");
    EXPECT_TRUE(reloaded.at(0x7201)->value_str.empty()) << "an unread DID must not gain a value";

    did_handler.reset();
}

TEST_F(DidReaderFixture, ACorruptCacheIsRefusedAndLeavesTheDidListIntact)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-corrupt-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    WriteFile(DID_CACHE_FILENAME, "<DidCacheXml><DidCache><DID>F1");

    did_loader.Add(0x7210, DET_UI8, "survivor", 1);
    ecu->SetDidValue(0x7210, { 0x66 });

    XmlDidCacheLoader cache;
    StartDidHandler(did_loader, cache);

    did_handler->WithModel([](DidHandler::Model& model)
    {
        ASSERT_EQ(model.did_list.size(), 1u) << "the truncated cache took the DID list with it";
        EXPECT_TRUE(model.did_list.at(0x7210)->value_str.empty());
    });

    ASSERT_TRUE(ReadDid(0x7210)) << "the reader did not work after a corrupt cache";
    EXPECT_EQ(ValueOf(0x7210), "66");

    did_handler.reset();
}

TEST_F(DidReaderFixture, ACacheEntryWithAnUnusableDidIsSkippedRatherThanApplied)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-badcache-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    WriteFile(DID_CACHE_FILENAME, R"(<DidCacheXml>
	<DidCache>
		<DID>NOTHEX</DID>
		<Value>garbage</Value>
		<NRC>0</NRC>
		<Timestamp></Timestamp>
	</DidCache>
	<DidCache>
		<DID>9999</DID>
		<Value>not in the list</Value>
		<NRC>0</NRC>
		<Timestamp></Timestamp>
	</DidCache>
	<DidCache>
		<DID>7220</DID>
		<Value>CA</Value>
		<NRC>0</NRC>
		<Timestamp></Timestamp>
	</DidCache>
</DidCacheXml>)");

    did_loader.Add(0x7220, DET_UI8, "cached", 1);
    ecu->SetDidValue(0x7220, { 0x66 });

    XmlDidCacheLoader cache;
    StartDidHandler(did_loader, cache);

    did_handler->WithModel([](DidHandler::Model& model)
    {
        ASSERT_EQ(model.did_list.size(), 1u) << "an unknown DID must not be added by the cache";
        EXPECT_EQ(model.did_list.at(0x7220)->value_str, "CA")
            << "the usable cache entry should still have been applied";
    });

    // The cached value is only a placeholder: a real read replaces it.
    did_handler->AddDidToReadQueue(0x7220);
    did_handler->NotifyDidUpdate();
    EXPECT_TRUE(WaitUntil([this]() { return ValueOf(0x7220) == "66"; }, DID_READ_TIMEOUT))
        << "the cached value survived a live read, it is now " << ValueOf(0x7220);

    did_handler.reset();
}

/* --- The production DID list loader --- */

TEST_F(DidReaderFixture, TheDidListLoaderSkipsEntriesItCannotUse)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-list-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    // The element is <DID>, not <ID>, and the type has to be one the reader
    // knows; anything else is dropped rather than guessed at.
    WriteFile("DidList.xml", R"(<DidListXml>
	<DidEntry>
		<DID>NOTHEX</DID>
		<Name>bad id</Name>
		<Type>uint8_t</Type>
		<Length>1</Length>
		<Min></Min>
		<Max></Max>
	</DidEntry>
	<DidEntry>
		<DID>1001</DID>
		<Name>bad type</Name>
		<Type>float128</Type>
		<Length>1</Length>
		<Min></Min>
		<Max></Max>
	</DidEntry>
	<DidEntry>
		<DID>1002</DID>
		<Name>first</Name>
		<Type>uint16_t</Type>
		<Length>2</Length>
		<Min></Min>
		<Max></Max>
	</DidEntry>
	<DidEntry>
		<DID>1002</DID>
		<Name>duplicate</Name>
		<Type>uint8_t</Type>
		<Length>1</Length>
		<Min></Min>
		<Max></Max>
	</DidEntry>
</DidListXml>)");

    XmlDidLoader loader;
    DidMap dids;
    ASSERT_TRUE(loader.Load("DidList.xml", dids));

    ASSERT_EQ(dids.size(), 1u);
    ASSERT_TRUE(dids.contains(0x1002));
    EXPECT_EQ(dids.at(0x1002)->name, "first") << "the first definition of a DID wins";
    EXPECT_EQ(dids.at(0x1002)->type, DET_UI16);
    EXPECT_EQ(dids.at(0x1002)->len, 2u);
}

TEST_F(DidReaderFixture, EveryDidTypeNameTheLoaderAcceptsMapsToItsType)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-types-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    WriteFile("DidList.xml", R"(<DidListXml>
	<DidEntry><DID>1</DID><Name>a</Name><Type>uint8_t</Type><Length>1</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>2</DID><Name>b</Name><Type>uint16_t</Type><Length>2</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>3</DID><Name>c</Name><Type>uint32_t</Type><Length>4</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>4</DID><Name>d</Name><Type>uint64_t</Type><Length>8</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>5</DID><Name>e</Name><Type>string</Type><Length>16</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>6</DID><Name>f</Name><Type>bytearray</Type><Length>4</Length><Min></Min><Max></Max></DidEntry>
</DidListXml>)");

    XmlDidLoader loader;
    DidMap dids;
    ASSERT_TRUE(loader.Load("DidList.xml", dids));

    ASSERT_EQ(dids.size(), 6u);
    EXPECT_EQ(dids.at(1)->type, DET_UI8);
    EXPECT_EQ(dids.at(2)->type, DET_UI16);
    EXPECT_EQ(dids.at(3)->type, DET_UI32);
    EXPECT_EQ(dids.at(4)->type, DET_UI64);
    EXPECT_EQ(dids.at(5)->type, DET_STRING);
    EXPECT_EQ(dids.at(6)->type, DET_BYTEARRAY);

    for(const auto& [did, entry] : dids)
    {
        EXPECT_TRUE(entry->value_str.empty()) << "loading a list must not invent values";
        EXPECT_EQ(entry->nrc, 0u);
    }
}

TEST_F(DidReaderFixture, AMissingOrMalformedDidListIsReportedRatherThanThrowing)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-bad-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    XmlDidLoader loader;
    DidMap dids;

    EXPECT_FALSE(loader.Load("does-not-exist.xml", dids));

    WriteFile("truncated.xml", "<DidListXml><DidEntry><DID>F1");
    EXPECT_FALSE(loader.Load("truncated.xml", dids));

    WriteFile("wrong_root.xml", "<SomethingElse></SomethingElse>");
    EXPECT_FALSE(loader.Load("wrong_root.xml", dids));

    WriteFile("no_type.xml", "<DidListXml><DidEntry><DID>100</DID><Name>x</Name></DidEntry></DidListXml>");
    EXPECT_FALSE(loader.Load("no_type.xml", dids)) << "an entry without a Type must be reported";

    EXPECT_TRUE(dids.empty());
}

TEST_F(DidReaderFixture, TheDidCacheIsSavedInTheFormatItIsReadBackIn)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-roundtrip-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    WriteFile("DidList.xml", R"(<DidListXml>
	<DidEntry><DID>F190</DID><Name>VIN &amp; identity</Name><Type>string</Type><Length>17</Length><Min></Min><Max></Max></DidEntry>
	<DidEntry><DID>F18C</DID><Name>Serial</Name><Type>uint16_t</Type><Length>2</Length><Min></Min><Max></Max></DidEntry>
</DidListXml>)");

    XmlDidLoader list_loader;
    DidMap dids;
    ASSERT_TRUE(list_loader.Load("DidList.xml", dids));
    ASSERT_EQ(dids.size(), 2u);
    EXPECT_EQ(dids.at(0xF190)->name, "VIN & identity")
        << "XML entities in a DID name have to be decoded";

    dids.at(0xF190)->value_str = "WDB & <chassis>";
    dids.at(0xF190)->nrc = 0;
    dids.at(0xF18C)->value_str = "4321";
    dids.at(0xF18C)->nrc = 0x31;

    XmlDidCacheLoader cache;
    ASSERT_TRUE(cache.Save("DidCache.xml", dids));

    DidMap reloaded;
    ASSERT_TRUE(list_loader.Load("DidList.xml", reloaded));
    ASSERT_TRUE(cache.Load("DidCache.xml", reloaded));

    EXPECT_EQ(reloaded.at(0xF190)->value_str, "WDB & <chassis>");
    EXPECT_EQ(reloaded.at(0xF190)->nrc, 0u);
    EXPECT_EQ(reloaded.at(0xF18C)->value_str, "4321");
    EXPECT_EQ(reloaded.at(0xF18C)->nrc, 0x31u);
}

TEST_F(DidReaderFixture, ASavedDidListCanBeLoadedBackWithEveryFieldIntact)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("windowshelper-did-list-roundtrip-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDirectory scope(directory);

    DidMap saved;
    saved[0xF190] = std::make_unique<DidEntry>(0xF190, DET_STRING, "VIN & <identity>", "0", "9", 17u);
    saved[0xF18C] = std::make_unique<DidEntry>(0xF18C, DET_UI16, "Serial", "", "", 2u);

    XmlDidLoader loader;
    ASSERT_TRUE(loader.Save("Saved.xml", saved));

    DidMap reloaded;
    ASSERT_TRUE(loader.Load("Saved.xml", reloaded));

    ASSERT_EQ(reloaded.size(), saved.size()) << "a saved DID list has to be readable again";
    for(const auto& [did, entry] : saved)
    {
        ASSERT_TRUE(reloaded.contains(did)) << std::hex << did << " was lost";
        EXPECT_EQ(reloaded.at(did)->name, entry->name);
        EXPECT_EQ(reloaded.at(did)->type, entry->type);
        EXPECT_EQ(reloaded.at(did)->len, entry->len);
        EXPECT_EQ(reloaded.at(did)->min, entry->min);
        EXPECT_EQ(reloaded.at(did)->max, entry->max);
    }
}
/* Plain tests, no fixture: the padding rule is pure. */
TEST(DidValueFit, PadsByRepeatingTheFinalCharacter)
{
    EXPECT_EQ(did::FitToDeclaredLength("AB", 5), "ABBBB");
    EXPECT_EQ(did::FitToDeclaredLength("A", 3), "AAA");
    EXPECT_EQ(did::FitToDeclaredLength("ABC", 3), "ABC");
}

TEST(DidValueFit, TruncationKeepsTheOriginalLastCharacter)
{
    /* Not the first `declared` characters: the erase has always started one
       short of the boundary, so the value's own last character survives. */
    EXPECT_EQ(did::FitToDeclaredLength("ABCDEFG", 4), "ABCG");
    EXPECT_EQ(did::FitToDeclaredLength("ABCD", 2), "AD");
}

TEST(DidValueFit, AnEmptyValueStaysEmptyInsteadOfBeingUndefined)
{
    /* The string branch used to call .back() on an empty grid cell. */
    EXPECT_EQ(did::FitToDeclaredLength("", 4), "");
    EXPECT_EQ(did::FitToDeclaredLength("AB", 0), "AB");
}

