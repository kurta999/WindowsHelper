// End-to-end tests for the sensor pipeline.
//
// A sensor broadcast starts as bytes on a socket and ends as an HTML file on
// disk. Everything between is the production code: the real Server and Session
// accept the connection, the real TcpMessageExecutor classifies the request,
// the real Sensors parses it, averages it over its integration window, keeps a
// rolling display window and renders the graphs from the template the project
// ships.
//
// Only the measurement database is stood in for - see HeadlessAppServices.

#include "support/E2ESupport.hpp"
#include "support/HeadlessAppServices.hpp"

#include "interface/ISensorObserver.hpp"

#include <gtest/gtest.h>

#include <boost/asio.hpp>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace e2e;

namespace
{
using boost::asio::ip::tcp;

// The field order SensorDataParser hands back, which is what Sensors indexes.
struct SensorPacket
{
    float scd_temp = 21.0f;
    float scd_hum = 40.0f;
    int scd_co2 = 600;
    int co = 3;
    float bme_temp = 22.0f;
    float bme_hum = 45.0f;
    float bme_pressure = 1013.0f;
    int bme_gas = 15000;
    int bme_timestamp = 0;
    int pm25 = 10;
    int pm10 = 20;
    int uv = 1;
    float r = 100.0f;
    float g = 110.0f;
    float b = 120.0f;
    int cct = 4000;
    int lux = 250;

    [[nodiscard]] std::string Render() const
    {
        std::ostringstream out;
        out << "MEAS_DATA SCD30 " << scd_temp << ' ' << scd_hum << ' ' << scd_co2
            << " CO " << co
            << " BME680 " << bme_temp << ' ' << bme_hum << ' ' << bme_pressure << ' '
            << bme_gas << ' ' << bme_timestamp
            << " HONEYWELL " << pm25 << ' ' << pm10
            << " UV " << uv
            << " RGB " << r << ' ' << g << ' ' << b << ' ' << cct << ' ' << lux;
        return out.str();
    }
};

// !\brief Records what the sensor panel would have been shown.
class RecordingSensorObserver final : public ISensorObserver
{
public:
    void OnMeasurementUpdated(const Measurement& measurement, std::size_t received_count) override
    {
        std::scoped_lock lock(m_mutex);
        m_measurements.push_back(measurement);
        m_lastCount = received_count;
    }

    [[nodiscard]] std::vector<Measurement> Measurements() const
    {
        std::scoped_lock lock(m_mutex);
        return m_measurements;
    }

    [[nodiscard]] std::size_t Count() const
    {
        std::scoped_lock lock(m_mutex);
        return m_measurements.size();
    }

    [[nodiscard]] std::size_t LastReceivedCount() const
    {
        std::scoped_lock lock(m_mutex);
        return m_lastCount;
    }

private:
    mutable std::mutex m_mutex;
    std::vector<Measurement> m_measurements;
    std::size_t m_lastCount = 0;
};

// !\brief Accepts connections and keeps whatever was written to each of them.
//
// Asynchronous rather than a thread blocked in accept(): closing an acceptor
// out from under a blocked accept() wakes it on Windows but not on Linux, so
// the blocking form deadlocks in the destructor there.
class CollectingListener
{
public:
    CollectingListener() :
        m_acceptor(m_io, tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)),
        m_port(m_acceptor.local_endpoint().port()),
        m_socket(m_io)
    {
        Accept();
        m_thread = std::thread([this]() { m_io.run(); });
    }

    ~CollectingListener()
    {
        /* Closed from the io_context's own thread, which cancels the pending
           accept; run() then has no work left and the thread finishes. */
        boost::asio::post(m_io, [this]()
        {
            boost::system::error_code ec;
            m_acceptor.close(ec);
            m_socket.close(ec);
        });
        m_thread.join();
    }

    CollectingListener(const CollectingListener&) = delete;
    CollectingListener& operator=(const CollectingListener&) = delete;

    [[nodiscard]] std::uint16_t Port() const { return m_port; }

    [[nodiscard]] std::vector<std::string> Received() const
    {
        std::scoped_lock lock(m_mutex);
        return m_received;
    }

private:
    void Accept()
    {
        m_acceptor.async_accept(m_socket, [this](const boost::system::error_code& error)
        {
            if(error)
                return;
            m_payload.clear();
            Read();
        });
    }

    void Read()
    {
        m_socket.async_read_some(boost::asio::buffer(m_chunk),
            [this](const boost::system::error_code& error, std::size_t read)
            {
                if(read > 0)
                    m_payload.append(m_chunk.data(), read);
                if(!error)
                {
                    Read();
                    return;
                }

                {
                    std::scoped_lock lock(m_mutex);
                    m_received.push_back(m_payload);
                }
                boost::system::error_code ignored;
                m_socket.close(ignored);
                Accept();
            });
    }

    boost::asio::io_context m_io;
    tcp::acceptor m_acceptor;
    std::uint16_t m_port;
    tcp::socket m_socket;
    std::array<char, 512> m_chunk{};
    std::string m_payload;
    mutable std::mutex m_mutex;
    std::vector<std::string> m_received;
    std::thread m_thread;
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

[[nodiscard]] std::filesystem::path ScratchDirectory(std::string_view tag)
{
    return std::filesystem::temp_directory_path() /
        ("windowshelper-sensor-e2e-" + std::string(tag) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
}

[[nodiscard]] std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// !\brief Puts the graph template the project ships into ./Graphs.
void InstallGraphTemplate()
{
    std::filesystem::create_directories("Graphs");
    const std::filesystem::path source =
        std::filesystem::path(WINDOWSHELPER_SOURCE_DIR) / "Graphs" / "template.html";
    std::filesystem::copy_file(source, "Graphs/template.html",
        std::filesystem::copy_options::overwrite_existing);
}

[[nodiscard]] std::uint16_t PickFreePort()
{
    boost::asio::io_context io;
    tcp::acceptor probe(io, tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
    const auto port = probe.local_endpoint().port();
    probe.close();
    return port;
}

class SensorPipelineTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Server::CSingleton::Destroy();
        Sensors::CSingleton::Destroy();
        ResetHeadlessAppServices();
        port = PickFreePort();
        Sensors::Get()->AddObserver(&observer);
    }

    void TearDown() override
    {
        Sensors::Get()->RemoveObserver(&observer);
        Server::CSingleton::Destroy();
        Sensors::CSingleton::Destroy();
    }

    void StartServer()
    {
        auto* server = Server::Get();
        /* This suite's subject is the real pipeline, so the sink the
           server hands broadcasts to is the real Sensors. */
        server->SetMeasurementSink(*Sensors::Get());
        /* As the composition root does: what to render when the listener
           comes up, rather than the server reaching for it. */
        server->SetGraphRefresh([]
        {
            DatabaseLogic::Get()->GenerateGraphs(0);
        });
        Sensors::Get()->SetServer(*server);
        Sensors::Get()->SetDatabase(*DatabaseLogic::Get());
        Sensors::Get()->SetBsec(*BsecHandler::Get());
        server->SetEnabled(true);
        server->SetPort(port);
        server->SetBindAddress("127.0.0.1");
        server->Init();
        ASSERT_TRUE(server->IsOk()) << "the listener never came up on port " << port;
    }

    // !\brief Delivers one broadcast the way a sensor would: connect, write, close.
    void Broadcast(const std::string& payload)
    {
        boost::asio::io_context io;
        tcp::socket socket(io);
        socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
        boost::asio::write(socket, boost::asio::buffer(payload));
        boost::system::error_code ec;
        socket.shutdown(tcp::socket::shutdown_both, ec);
    }

    // !\brief Delivers `count` broadcasts and waits until the pipeline saw them all.
    [[nodiscard]] bool BroadcastAndWait(const SensorPacket& packet, std::size_t count)
    {
        const std::size_t before = observer.Count();
        for(std::size_t index = 0; index < count; ++index)
            Broadcast(packet.Render());
        return WaitUntil([&]() { return observer.Count() >= before + count; });
    }

    std::uint16_t port = 0;
    RecordingSensorObserver observer;
};
}

/* --- From the socket into the sensor window --- */

TEST_F(SensorPipelineTest, ABroadcastBecomesAMeasurementTheGuiWouldShow)
{
    StartServer();

    SensorPacket packet;
    packet.bme_temp = 23.5f;
    packet.scd_co2 = 812;
    packet.pm25 = 7;
    packet.lux = 333;
    ASSERT_TRUE(BroadcastAndWait(packet, 1)) << "the broadcast never reached the sensor pipeline";

    const auto measurements = observer.Measurements();
    ASSERT_EQ(measurements.size(), 1u);
    EXPECT_FLOAT_EQ(measurements[0].temp, 23.5f) << "the BME680 temperature is the one that is used";
    EXPECT_EQ(measurements[0].co2, 812);
    EXPECT_EQ(measurements[0].pm25, 7);
    EXPECT_EQ(measurements[0].lux, 333);
    EXPECT_FALSE(measurements[0].time.empty()) << "every measurement is stamped with a local time";
    EXPECT_EQ(observer.LastReceivedCount(), 1u);
}

TEST_F(SensorPipelineTest, APacketWithTooFewFieldsIsDroppedWithoutDisturbingTheNextOne)
{
    StartServer();

    Broadcast("MEAS_DATA 1 2 3");
    Broadcast("MEAS_DATA no numbers at all");
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(observer.Count(), 0u) << "an incomplete packet must not produce a measurement";

    SensorPacket packet;
    ASSERT_TRUE(BroadcastAndWait(packet, 1)) << "a bad packet stopped the pipeline";
    EXPECT_EQ(observer.Count(), 1u);
}

TEST_F(SensorPipelineTest, MeasurementsAreAveragedOverTheIntegrationWindow)
{
    Sensors::Get()->SetIntegrationTime(0);  /* every broadcast closes the window */
    StartServer();

    SensorPacket first;
    first.bme_temp = 20.0f;
    first.scd_co2 = 400;
    SensorPacket second;
    second.bme_temp = 30.0f;
    second.scd_co2 = 600;

    // The first broadcast opens the window, the second closes it, so the stored
    // measurement is the average of the two.
    Broadcast(first.Render());
    ASSERT_TRUE(WaitUntil([&]() { return observer.Count() >= 1; }));
    std::this_thread::sleep_for(1100ms);  /* the window is measured in whole seconds */
    Broadcast(second.Render());

    ASSERT_TRUE(WaitUntil([]() { return !InsertedMeasurements().empty(); }))
        << "no averaged measurement was written to the database";

    const auto inserted = InsertedMeasurements();
    ASSERT_EQ(inserted.size(), 1u);
    EXPECT_FLOAT_EQ(inserted[0].temp, 25.0f) << "the two temperatures should have been averaged";
    EXPECT_EQ(inserted[0].co2, 500);
    EXPECT_EQ(inserted[0].cnt, 1) << "Finalize collapses the sample count";
}

TEST_F(SensorPipelineTest, MeasurementsInsideTheWindowAreNotStoredYet)
{
    Sensors::Get()->SetIntegrationTime(3600);
    StartServer();

    SensorPacket packet;
    ASSERT_TRUE(BroadcastAndWait(packet, 3));

    std::this_thread::sleep_for(100ms);
    EXPECT_TRUE(InsertedMeasurements().empty())
        << "an unfinished integration window must not reach the database";
    EXPECT_EQ(observer.Count(), 3u) << "the GUI still sees every raw reading";
    EXPECT_EQ(observer.LastReceivedCount(), 3u);
}

TEST_F(SensorPipelineTest, TheRollingDisplayWindowIsBoundedByTheGraphResolution)
{
    Sensors::Get()->SetIntegrationTime(0);
    Sensors::Get()->SetGraphResolution(3);
    StartServer();

    // Each pair of broadcasts a second apart finishes one window.
    SensorPacket packet;
    for(int round = 0; round < 6; ++round)
    {
        packet.bme_temp = 20.0f + static_cast<float>(round);
        Broadcast(packet.Render());
        std::this_thread::sleep_for(1100ms);
        Broadcast(packet.Render());
        ASSERT_TRUE(WaitUntil([&]() { return InsertedMeasurements().size() >= static_cast<std::size_t>(round + 1); }))
            << "window " << round << " never closed";
    }

    EXPECT_LE(Sensors::Get()->GetMeasurements().size(), 3u)
        << "the display window grew past the configured graph resolution";
    EXPECT_FALSE(Sensors::Get()->GetMeasurements().empty());
}

TEST_F(SensorPipelineTest, ResettingClearsTheReceivedCounterAndTellsTheGui)
{
    StartServer();

    SensorPacket packet;
    ASSERT_TRUE(BroadcastAndWait(packet, 2));
    ASSERT_EQ(observer.LastReceivedCount(), 2u);

    Sensors::Get()->ResetMeasurements();
    EXPECT_EQ(observer.LastReceivedCount(), 0u);

    ASSERT_TRUE(BroadcastAndWait(packet, 1));
    EXPECT_EQ(observer.LastReceivedCount(), 1u) << "the counter should start over";
}

/* --- Forwarding --- */

TEST_F(SensorPipelineTest, AnAcceptedBroadcastIsForwardedVerbatimToTheConfiguredEndpoints)
{
    CollectingListener first;
    CollectingListener second;
    Server::Get()->SetForwardIpAddress(0, "127.0.0.1:" + std::to_string(first.Port()));
    Server::Get()->SetForwardIpAddress(1, "127.0.0.1:" + std::to_string(second.Port()));
    StartServer();

    SensorPacket packet;
    const std::string payload = packet.Render();
    ASSERT_TRUE(BroadcastAndWait(packet, 1));

    ASSERT_TRUE(WaitUntil([&]() { return !first.Received().empty() && !second.Received().empty(); }))
        << "the measurement was not forwarded to both endpoints";
    EXPECT_EQ(first.Received().front(), payload) << "the payload was altered on the way";
    EXPECT_EQ(second.Received().front(), payload);
}

TEST_F(SensorPipelineTest, APacketThatDoesNotParseIsNotForwarded)
{
    CollectingListener listener;
    Server::Get()->SetForwardIpAddress(0, "127.0.0.1:" + std::to_string(listener.Port()));
    StartServer();

    Broadcast("MEAS_DATA 1 2 3");
    std::this_thread::sleep_for(300ms);

    EXPECT_TRUE(listener.Received().empty())
        << "a packet the pipeline rejected must not be passed on";
}

TEST_F(SensorPipelineTest, AForwardEndpointThatIsNotThereDoesNotStopThePipeline)
{
    // Nothing is listening on this port, so the blocking send has to give up
    // and let the measurement carry on being processed.
    Server::Get()->SetForwardIpAddress(0, "127.0.0.1:" + std::to_string(PickFreePort()));
    StartServer();

    SensorPacket packet;
    EXPECT_TRUE(BroadcastAndWait(packet, 1)) << "a dead forward endpoint stalled the pipeline";
}

/* --- Graph rendering --- */

TEST_F(SensorPipelineTest, TheGraphFilesAreRenderedFromTheTemplateTheProjectShips)
{
    ScopedWorkingDirectory scope(ScratchDirectory("graphs"));
    InstallGraphTemplate();
    Sensors::Get()->Init();
    Sensors::Get()->SetIntegrationTime(0);
    StartServer();

    SensorPacket packet;
    packet.bme_temp = 24.0f;
    packet.scd_co2 = 777;
    Broadcast(packet.Render());
    ASSERT_TRUE(WaitUntil([&]() { return observer.Count() >= 1; }));
    std::this_thread::sleep_for(1100ms);
    Broadcast(packet.Render());
    ASSERT_TRUE(WaitUntil([]() { return !InsertedMeasurements().empty(); }));

    Sensors::Get()->WriteGraphs();

    for(const char* name : { "Temperature.html", "Humidity.html", "CO2.html", "VOC.html",
            "CO.html", "PM25.html", "PM10.html", "Pressure.html", "Lux.html", "CCT.html",
            "R.html", "G.html", "B.html", "UV.html" })
    {
        const std::filesystem::path path = std::filesystem::path("Graphs") / name;
        ASSERT_TRUE(std::filesystem::exists(path)) << name << " was not written";
        EXPECT_GT(std::filesystem::file_size(path), 0u) << name << " is empty";
    }

    const std::string temperature = ReadFile("Graphs/Temperature.html");
    EXPECT_NE(temperature.find("Latest Temperature readings"), std::string::npos)
        << "the template placeholders were not filled in";
    EXPECT_NE(temperature.find("24.0"), std::string::npos)
        << "the measured temperature is missing from the rendered graph";

    const std::string co2 = ReadFile("Graphs/CO2.html");
    EXPECT_NE(co2.find("777"), std::string::npos);
    /* The rendered page is JavaScript, so braces are expected; an empty pair
       is not, because that is what an unsubstituted placeholder looks like. */
    EXPECT_EQ(co2.find("{}"), std::string::npos) << "an unsubstituted placeholder was left behind";
    EXPECT_GT(co2.size(), ReadFile(std::filesystem::path(WINDOWSHELPER_SOURCE_DIR) /
        "Graphs" / "template.html").size() / 2) << "the rendered graph is suspiciously short";
}

TEST_F(SensorPipelineTest, WithoutATemplateNoGraphFileIsTouched)
{
    // A missing template disables the graph module. It must not truncate the
    // graphs a previous run wrote.
    ScopedWorkingDirectory scope(ScratchDirectory("no-template"));
    std::filesystem::create_directories("Graphs");
    std::ofstream("Graphs/Temperature.html", std::ios::binary) << "previous contents";

    Sensors::Get()->Init();
    Sensors::Get()->WriteGraphs();

    EXPECT_EQ(ReadFile("Graphs/Temperature.html"), "previous contents");
}

TEST_F(SensorPipelineTest, TheHttpEndpointServesTheGraphTheSensorPipelineJustWrote)
{
    // The whole loop: a sensor posts a measurement, the pipeline renders a
    // graph from it, and a browser asks the same server for that graph.
    ScopedWorkingDirectory scope(ScratchDirectory("served"));
    InstallGraphTemplate();
    Sensors::Get()->Init();
    Sensors::Get()->SetIntegrationTime(0);
    StartServer();

    SensorPacket packet;
    packet.scd_co2 = 1234;
    Broadcast(packet.Render());
    ASSERT_TRUE(WaitUntil([&]() { return observer.Count() >= 1; }));
    std::this_thread::sleep_for(1100ms);
    Broadcast(packet.Render());
    ASSERT_TRUE(WaitUntil([]() { return !InsertedMeasurements().empty(); }));
    Sensors::Get()->WriteGraphs();

    boost::asio::io_context io;
    tcp::socket socket(io);
    socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
    const std::string request = "GET /CO2 HTTP/1.1\r\nHost: localhost\r\n\r\n";
    boost::asio::write(socket, boost::asio::buffer(request));

    std::string response;
    std::array<char, 4096> chunk{};
    boost::system::error_code ec;
    for(;;)
    {
        const std::size_t read = socket.read_some(boost::asio::buffer(chunk), ec);
        if(read > 0)
            response.append(chunk.data(), read);
        if(ec)
            break;
    }

    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n")) << response.substr(0, 120);
    EXPECT_NE(response.find("1234"), std::string::npos)
        << "the served graph does not contain the measurement that produced it";
}
