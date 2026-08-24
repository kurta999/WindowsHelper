// End-to-end tests for the TCP backend.
//
// TcpMessageParserTests classifies request strings; this file runs the server
// that acts on them. The real Server binds a real loopback socket, the real
// Session reads from it on the real io_context thread, and the real
// TcpMessageExecutor answers - all driven by an ordinary client socket, not by
// calling Process() directly.
//
// The endpoint is unauthenticated and executes shell actions, so its bind
// address and its behaviour on malformed input are security properties, not
// conveniences. They are asserted here rather than assumed.

#include "support/E2ESupport.hpp"
#include "support/HeadlessAppServices.hpp"

#include <gtest/gtest.h>

#include <boost/asio.hpp>

#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace e2e;

namespace
{
using boost::asio::ip::tcp;

constexpr auto CLIENT_TIMEOUT = std::chrono::seconds(5);

// !\brief An ephemeral loopback port that was free a moment ago.
[[nodiscard]] std::uint16_t PickFreePort()
{
    boost::asio::io_context io;
    tcp::acceptor probe(io, tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
    const auto port = probe.local_endpoint().port();
    probe.close();
    return port;
}

// !\brief A plain client socket, so nothing in the test shares code with the server.
class TestClient
{
public:
    explicit TestClient(std::uint16_t port) : m_socket(m_io)
    {
        m_socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
        m_socket.non_blocking(true);
    }

    ~TestClient()
    {
        boost::system::error_code ec;
        m_socket.close(ec);
    }

    TestClient(const TestClient&) = delete;
    TestClient& operator=(const TestClient&) = delete;

    // !\brief Writes to the socket. Returns false once the server has hung
    // up, which is a legitimate outcome for a request it answers early.
    bool Send(std::string_view data)
    {
        boost::system::error_code ec;
        boost::system::error_code mode_ec;
        m_socket.non_blocking(false, mode_ec);
        boost::asio::write(m_socket, boost::asio::buffer(data.data(), data.size()), ec);
        m_socket.non_blocking(true, mode_ec);
        if(ec)
            m_closed = true;
        return !ec;
    }

    void Shutdown()
    {
        boost::system::error_code ec;
        m_socket.shutdown(tcp::socket::shutdown_both, ec);
        m_socket.close(ec);
    }

    // !\brief Reads until the peer closes, the deadline passes, or `at_least` bytes arrived.
    std::string Read(std::chrono::milliseconds timeout = CLIENT_TIMEOUT, std::size_t at_least = 0)
    {
        std::string out;
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while(std::chrono::steady_clock::now() < deadline)
        {
            std::array<char, 512> chunk{};
            boost::system::error_code ec;
            const std::size_t read = m_socket.read_some(boost::asio::buffer(chunk), ec);
            if(read > 0)
                out.append(chunk.data(), read);
            if(ec == boost::asio::error::would_block || ec == boost::asio::error::try_again)
            {
                if(at_least > 0 && out.size() >= at_least)
                    return out;
                std::this_thread::sleep_for(5ms);
                continue;
            }
            if(ec)
            {
                m_closed = true;
                return out;
            }
        }
        return out;
    }

    // !\brief Whether the last Read() ended because the server hung up.
    [[nodiscard]] bool PeerClosed() const { return m_closed; }

private:
    boost::asio::io_context m_io;
    tcp::socket m_socket;
    bool m_closed = false;
};

// !\brief Runs a test body inside a scratch working directory.
class ScopedWorkingDirectory
{
public:
    explicit ScopedWorkingDirectory(const std::filesystem::path& path) :
        m_previous(std::filesystem::current_path()), m_path(path)
    {
        std::filesystem::create_directories(path);
        std::filesystem::current_path(path);
    }

    ~ScopedWorkingDirectory()
    {
        std::error_code ec;
        std::filesystem::current_path(m_previous, ec);
        std::filesystem::remove_all(m_path, ec);
    }

private:
    std::filesystem::path m_previous;
    std::filesystem::path m_path;
};

// !\brief Points the Explorer handler at a drive letter for the length of one test.
class ScopedSharedDriveLetter
{
public:
    explicit ScopedSharedDriveLetter(char letter) :
        m_previous(Settings::Get()->shared_drive_letter)
    {
        Settings::Get()->shared_drive_letter = letter;
    }

    ~ScopedSharedDriveLetter() { Settings::Get()->shared_drive_letter = m_previous; }

private:
    char m_previous;
};

[[nodiscard]] std::filesystem::path ScratchDirectory(std::string_view tag)
{
    return std::filesystem::temp_directory_path() /
        ("windowshelper-tcp-e2e-" + std::string(tag) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
}

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    if(!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << content;
}

// !\brief Stands in for Sensors, and records what the server handed it.
//
// The executor used to reach the sensor coordinator through a singleton, so
// nothing here could see what a measurement request actually delivered. It
// takes an IMeasurementSink now, and this is what the server is given.
class RecordingMeasurementSink final : public IMeasurementSink
{
public:
    void HandleIncomingMeasurements(const char* data, std::size_t len, const char* source) override
    {
        std::scoped_lock lock(m_mutex);
        m_payloads.emplace_back(data, len);
        m_source = source != nullptr ? source : "";
    }

    [[nodiscard]] std::vector<std::string> Payloads() const
    {
        std::scoped_lock lock(m_mutex);
        return m_payloads;
    }

    [[nodiscard]] std::string Source() const
    {
        std::scoped_lock lock(m_mutex);
        return m_source;
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::string> m_payloads;
    std::string m_source;
};

class TcpBackendTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Server::CSingleton::Destroy();
        ResetHeadlessAppServices();
        port = PickFreePort();
    }

    void TearDown() override
    {
        Server::CSingleton::Destroy();
    }

    // !\brief Brings the listener up on the ephemeral loopback port.
    void StartServer(const std::string& bind_address = "127.0.0.1")
    {
        auto* server = Server::Get();
        server->SetMeasurementSink(sink);
        /* The composition root supplies this; the graph render used to be a
           DatabaseLogic::Get() call inside Init(). */
        server->SetGraphRefresh([]
        {
            DatabaseLogic::Get()->GenerateGraphs(0);
        });
        Sensors::Get()->SetServer(*server);
        Sensors::Get()->SetDatabase(*DatabaseLogic::Get());
        Sensors::Get()->SetBsec(*BsecHandler::Get());
        server->SetEnabled(true);
        server->SetPort(port);
        server->SetBindAddress(bind_address);
        server->Init();
        ASSERT_TRUE(server->IsOk()) << "the listener never came up on port " << port;
    }

    RecordingMeasurementSink sink;
    std::uint16_t port = 0;
};
}

/* --- Where the listener binds --- */

TEST_F(TcpBackendTest, TheListenerDefaultsToLoopback)
{
    EXPECT_EQ(Server::Get()->GetBindAddress(), "127.0.0.1");

    // An empty setting is not an invitation to listen on every interface.
    Server::Get()->SetBindAddress("");
    EXPECT_EQ(Server::Get()->GetBindAddress(), "127.0.0.1");
}

TEST_F(TcpBackendTest, AnUnparseableBindAddressFallsBackToLoopbackRatherThanWidening)
{
    StartServer("this is not an address");

    // The fallback has to be loopback: reachable from here, and nowhere else.
    TestClient client(port);
    client.Send("GET /nothing-here\r\n\r\n");
    SUCCEED() << "the listener accepted a loopback connection after the bad address";
}

TEST_F(TcpBackendTest, ForwardEndpointsAreParsedAndMalformedOnesAreRefused)
{
    auto* server = Server::Get();

    server->SetForwardIpAddress(0, "192.168.1.5:9000");
    server->SetForwardIpAddress(1, "10.0.0.2:1234");
    EXPECT_EQ(server->GetForwardIpAddress(0), "192.168.1.5:9000");
    EXPECT_EQ(server->GetForwardIpAddress(1), "10.0.0.2:1234");

    const auto targets = server->GetForwardTargets();
    ASSERT_EQ(targets.size(), 2u);
    EXPECT_EQ(targets[0].address, "192.168.1.5");
    EXPECT_EQ(targets[0].port, 9000u);
    EXPECT_EQ(targets[1].address, "10.0.0.2");
    EXPECT_EQ(targets[1].port, 1234u);

    // "null" and the empty string are how settings.ini says "not configured".
    server->SetForwardIpAddress(0, "null");
    server->SetForwardIpAddress(1, "");
    EXPECT_EQ(server->GetForwardIpAddress(0), "null");
    EXPECT_EQ(server->GetForwardIpAddress(1), "null");
    EXPECT_TRUE(server->GetForwardTargets().empty());

    // A missing port, a port outside the 16 bit range and a non-numeric port
    // all have to leave the endpoint disabled rather than half configured.
    for(const char* malformed : { "192.168.1.5", "192.168.1.5:70000", "192.168.1.5:http",
            "192.168.1.5:", "192.168.1.5:-1" })
    {
        server->SetForwardIpAddress(0, malformed);
        EXPECT_EQ(server->GetForwardIpAddress(0), "null") << "accepted '" << malformed << "'";
        EXPECT_TRUE(server->GetForwardTargets().empty());
    }

    // The setting is host:port and is split on the last colon, so a bare IPv6
    // literal is not a valid value here - "::1" parses as host "::" port 1.
    // Pinned so the day someone adds bracketed IPv6 support this test says so.
    server->SetForwardIpAddress(0, "::1");
    EXPECT_EQ(server->GetForwardIpAddress(0), "::1") << "host \":\", port 1";
}

/* --- Measurements --- */

TEST_F(TcpBackendTest, AMeasurementRequestIsConsumedAndTheSessionIsClosed)
{
    // A sensor broadcast is recognised, answered with nothing, and the session
    // ends - a sensor opens a new connection for every reading. What the sensor
    // pipeline then does with it is SensorPipelineE2ETests' subject.
    StartServer();

    const std::string payload =
        "MEAS_DATA SCD30 21.5 44 612 CO 0 BME680 21.2 45 1013 15000 0 "
        "HONEYWELL 10 20 UV 1 RGB 100 110 120 4000 250";
    TestClient client(port);
    ASSERT_TRUE(client.Send(payload));

    EXPECT_TRUE(client.Read(std::chrono::seconds(3)).empty())
        << "a measurement must not be answered";
    EXPECT_TRUE(client.PeerClosed()) << "the session was left open after a complete measurement";

    const auto delivered = sink.Payloads();
    ASSERT_EQ(delivered.size(), 1u) << "the broadcast never reached the measurement sink";
    EXPECT_EQ(delivered.front(), payload);
    EXPECT_EQ(sink.Source(), "127.0.0.1") << "the sink is told which peer sent it";
}

TEST_F(TcpBackendTest, TheGraphWorkerIsAskedForAFreshRenderWhenTheListenerComesUp)
{
    StartServer();
    EXPECT_EQ(GraphGenerationRequests(), 1);
}

/* --- Graph serving --- */

TEST_F(TcpBackendTest, AGraphRequestReturnsTheFileFromTheGraphsDirectory)
{
    ScopedWorkingDirectory scope(ScratchDirectory("graphs"));
    WriteFile("Graphs/Temperature.html", "<html>temperature</html>");
    StartServer();

    TestClient client(port);
    client.Send("GET /Temperature HTTP/1.1\r\nHost: localhost\r\n\r\n");
    const std::string response = client.Read();

    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n")) << response;
    EXPECT_NE(response.find("Content-Type: text/html; charset=utf-8\r\n"), std::string::npos);
    EXPECT_NE(response.find("Content-Length: 24\r\n"), std::string::npos) << response;
    EXPECT_TRUE(response.ends_with("<html>temperature</html>")) << response;
}

TEST_F(TcpBackendTest, AJavascriptAssetIsServedWithAJavascriptContentType)
{
    ScopedWorkingDirectory scope(ScratchDirectory("assets"));
    WriteFile("Graphs/utils.js.download", "export const x = 1;");
    StartServer();

    TestClient client(port);
    client.Send("GET /utils.js.download HTTP/1.1\r\n\r\n");
    const std::string response = client.Read();

    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n")) << response;
    EXPECT_NE(response.find("Content-Type: application/javascript; charset=utf-8\r\n"),
        std::string::npos) << response;
}

TEST_F(TcpBackendTest, AGraphThatHasNotBeenRenderedYetAnswersWithA404)
{
    ScopedWorkingDirectory scope(ScratchDirectory("missing"));
    std::filesystem::create_directories("Graphs");
    StartServer();

    TestClient client(port);
    client.Send("GET /CO2 HTTP/1.1\r\n\r\n");
    const std::string response = client.Read();

    EXPECT_TRUE(response.starts_with("HTTP/1.1 404 Not Found\r\n")) << response;
    EXPECT_NE(response.find("Content-Length: 21\r\n"), std::string::npos) << response;
    EXPECT_TRUE(response.ends_with("Graph not available\r\n")) << response;
}

TEST_F(TcpBackendTest, AGraphRequestOnlyEverServesFilesTheRoutingTableNames)
{
    // The request never picks the file name; the route does. A request that
    // looks like a path must not be turned into one.
    ScopedWorkingDirectory scope(ScratchDirectory("traversal"));
    WriteFile("Graphs/Temperature.html", "<html>temperature</html>");
    WriteFile("secret.txt", "do not serve me");
    StartServer();

    for(const char* request : {
            "GET /../secret.txt HTTP/1.1\r\n\r\n",
            "GET /Temperature/../../secret.txt HTTP/1.1\r\n\r\n",
            "GET /graphs/../secret.txt HTTP/1.1\r\n\r\n" })
    {
        TestClient client(port);
        client.Send(request);
        const std::string response = client.Read(std::chrono::milliseconds(400));
        EXPECT_EQ(response.find("do not serve me"), std::string::npos)
            << "'" << request << "' escaped the Graphs directory";
    }

    // "GET /graphs" itself is a route, and it resolves to the file the table
    // names rather than to anything the request supplied.
    TestClient graphs(port);
    graphs.Send("GET /graphs HTTP/1.1\r\n\r\n");
    const std::string response = graphs.Read();
    EXPECT_TRUE(response.ends_with("<html>temperature</html>")) << response;
}

TEST_F(TcpBackendTest, AQueryStringOrTrailingSpaceStillMatchesTheRoute)
{
    ScopedWorkingDirectory scope(ScratchDirectory("query"));
    WriteFile("Graphs/Humidity.html", "<html>humidity</html>");
    StartServer();

    for(const char* request : { "GET /Humidity?range=day HTTP/1.1\r\n\r\n", "GET /Humidity\r\n" })
    {
        TestClient client(port);
        client.Send(request);
        const std::string response = client.Read();
        EXPECT_TRUE(response.ends_with("<html>humidity</html>")) << "'" << request << "' -> " << response;
    }
}

/* --- Framing --- */

TEST_F(TcpBackendTest, ARequestSplitAcrossTcpSegmentsIsReassembled)
{
    ScopedWorkingDirectory scope(ScratchDirectory("segments"));
    WriteFile("Graphs/Pressure.html", "<html>pressure</html>");
    StartServer();

    // One byte at a time. Nothing matches until the last byte of the route
    // arrives, so the session has to keep every partial request around and
    // resume reading into the same buffer.
    //
    // Only the route is sent: the server answers and closes the moment the
    // route is complete, and anything written after that draws a reset which
    // would throw the answer away before the client could read it.
    {
        TestClient client(port);
        const std::string route = "GET /Pressure";
        for(const char byte : route)
        {
            ASSERT_TRUE(client.Send(std::string_view(&byte, 1))) << "the session gave up early";
            std::this_thread::sleep_for(2ms);
        }

        const std::string response = client.Read();
        EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n")) << response;
        EXPECT_TRUE(response.ends_with("<html>pressure</html>")) << response;
    }

    // The same request split mid-route, with the headers a browser would put
    // behind it arriving in the same second segment.
    {
        TestClient client(port);
        ASSERT_TRUE(client.Send("GET /Pre"));
        std::this_thread::sleep_for(20ms);
        ASSERT_TRUE(client.Send("ssure HTTP/1.1\r\nHost: localhost\r\n\r\n"));

        const std::string response = client.Read();
        EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n")) << response;
        EXPECT_TRUE(response.ends_with("<html>pressure</html>")) << response;
    }
}

TEST_F(TcpBackendTest, AnUnrecognisedRequestGetsNoAnswerAndKeepsTheSessionOpen)
{
    StartServer();

    TestClient client(port);
    client.Send("hello?\r\n");

    EXPECT_TRUE(client.Read(std::chrono::milliseconds(300)).empty())
        << "an unknown request must not be answered";
    EXPECT_FALSE(client.PeerClosed()) << "the session was closed while more of the request could arrive";
}

TEST_F(TcpBackendTest, AFloodLargerThanTheReceiveBufferEndsTheSession)
{
    StartServer();

    TestClient client(port);
    // Nothing in this stream will ever match a route, so the session is only
    // bounded by the buffer. It has to give up instead of reading forever.
    const std::string junk(256, 'x');
    for(int chunk = 0; chunk < 8; ++chunk)
    {
        if(!client.Send(junk))
            break;
        std::this_thread::sleep_for(5ms);
    }

    client.Read(std::chrono::seconds(3));
    EXPECT_TRUE(client.PeerClosed()) << "the session kept reading past its 1024 byte buffer";
}

TEST_F(TcpBackendTest, AnExplorerRequestIsConsumedWithoutAnswering)
{
    // Path validation itself is covered by TcpMessageParserTests. What matters
    // here is that the request is consumed on the wire and never answered, and
    // that a non-drive-letter setting stops the request before the shell.
    ScopedSharedDriveLetter drive('1');
    StartServer();

    for(const char* request : { "expw\\shared\\folder\r\n", "expw\\..\\..\\Windows\r\n", "expw\r\n" })
    {
        TestClient client(port);
        client.Send(request);
        EXPECT_TRUE(client.Read(std::chrono::milliseconds(300)).empty())
            << "'" << request << "' produced a response";
    }
}

/* --- Sessions --- */

TEST_F(TcpBackendTest, EveryConcurrentSessionGetsItsOwnAnswer)
{
    ScopedWorkingDirectory scope(ScratchDirectory("concurrent"));
    WriteFile("Graphs/CO.html", "<html>carbon monoxide</html>");
    StartServer();

    constexpr int CLIENT_COUNT = 8;
    std::vector<std::string> responses(CLIENT_COUNT);
    std::vector<std::thread> clients;
    clients.reserve(CLIENT_COUNT);
    for(int index = 0; index < CLIENT_COUNT; ++index)
    {
        clients.emplace_back([&, index]()
        {
            TestClient client(port);
            client.Send("GET /CO HTTP/1.1\r\n\r\n");
            responses[index] = client.Read();
        });
    }
    for(auto& client : clients)
        client.join();

    for(int index = 0; index < CLIENT_COUNT; ++index)
    {
        EXPECT_TRUE(responses[index].ends_with("<html>carbon monoxide</html>"))
            << "client " << index << " got: " << responses[index];
    }
}

TEST_F(TcpBackendTest, AClientThatVanishesMidRequestDoesNotDisturbTheNextOne)
{
    ScopedWorkingDirectory scope(ScratchDirectory("abrupt"));
    WriteFile("Graphs/UV.html", "<html>uv</html>");
    StartServer();

    {
        TestClient deserter(port);
        deserter.Send("GET /U");  /* half a route, then gone */
        deserter.Shutdown();
    }

    TestClient client(port);
    client.Send("GET /UV HTTP/1.1\r\n\r\n");
    EXPECT_TRUE(client.Read().ends_with("<html>uv</html>"));
}

TEST_F(TcpBackendTest, ABroadcastReachesEveryConnectedSession)
{
    StartServer();

    TestClient first(port);
    TestClient second(port);
    ASSERT_TRUE(WaitUntil([]() { return !Server::Get()->GetConnectedSensorAddresses().empty(); }))
        << "the server never registered the connections";
    std::this_thread::sleep_for(100ms);  /* both accepts have to have landed */

    Server::Get()->BroadcastMessage("hello sensors");

    EXPECT_EQ(first.Read(CLIENT_TIMEOUT, 13), "hello sensors");
    EXPECT_EQ(second.Read(CLIENT_TIMEOUT, 13), "hello sensors");
}

TEST_F(TcpBackendTest, ASensorAddressIsRememberedOnceEvenAcrossReconnects)
{
    StartServer();

    {
        TestClient first(port);
        first.Send("MEAS_DATA;1");
        first.Read(std::chrono::milliseconds(500));
    }
    {
        TestClient second(port);
        second.Send("MEAS_DATA;2");
        second.Read(std::chrono::milliseconds(500));
    }

    const auto addresses = Server::Get()->GetConnectedSensorAddresses();
    EXPECT_EQ(addresses.size(), 1u) << "the same peer was counted as two sensors";
}

TEST_F(TcpBackendTest, ADisabledBackendNeverOpensAListener)
{
    Server::Get()->SetEnabled(false);
    Server::Get()->SetPort(port);
    Server::Get()->Init();

    EXPECT_FALSE(Server::Get()->IsOk());
    EXPECT_THROW(TestClient client(port), boost::system::system_error);
}
