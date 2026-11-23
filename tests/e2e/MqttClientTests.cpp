#include "MqttClient.hpp"
#include "MqttBroker.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

namespace
{
using namespace mqtt;
using namespace std::chrono_literals;

std::string Environment(const char* key)
{
    if(const char* value = std::getenv(key))
        return value;
    return {};
}

Profile Broker(const std::string& uri, bool version5 = true)
{
    Profile profile;
    profile.id = NewId();
    profile.name = "Loopback";
    profile.clientId = "wh-" + profile.id.substr(0, 20);
    profile.uri = uri;
    profile.mqtt5 = version5;
    profile.reconnect = false;
    profile.connectTimeout = 3;
    profile.caFile = Environment("WINDOWSHELPER_MQTT_TEST_CA");
    return profile;
}

template<typename Predicate>
bool Await(Client& client, Predicate ready, std::vector<Event>& observed)
{
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    do
    {
        auto events = client.Poll();
        std::ranges::move(events, std::back_inserter(observed));
        if(ready())
            return true;
        std::this_thread::sleep_for(20ms);
    } while(std::chrono::steady_clock::now() < deadline);
    for(const auto& event : observed)
        std::cerr << event.topic << " " << event.result << " (" << event.reason << ")" << std::endl;
    return false;
}

bool Seen(const std::vector<Event>& events, EventKind kind, const std::string& topic, const std::string& payload)
{
    return std::ranges::any_of(events, [&](const Event& event)
    {
        return event.kind == kind && event.topic == topic && event.payload == payload;
    });
}

TEST(MqttConfig, WorkspaceRetainsBinaryAndExportsPortableProfiles)
{
    auto profile = Broker("ws://localhost:8080/mqtt");
    profile.rememberSecrets = true;
    profile.autoConnect = true;
    profile.subscriptions.push_back({"$share/bench/telemetry/+", "Bench", 2});
    profile.confirmedSubscriptions = profile.subscriptions;
    profile.templates.push_back({"Binary", "Hex", {.topic = "telemetry/test", .payload = std::string("\0\x80", 2), .qos = 2}});
    profile.watches.push_back({"Temperature", "telemetry/test", "/temperature", 15});

    const auto roundTrip = ReadWorkspace(WriteWorkspace({profile})).at(0);
    EXPECT_EQ(roundTrip.templates.at(0).message.payload, std::string("\0\x80", 2));
    EXPECT_EQ(roundTrip.subscriptions, profile.subscriptions);
    EXPECT_EQ(roundTrip.confirmedSubscriptions, profile.confirmedSubscriptions);
    EXPECT_EQ(roundTrip.watches.at(0).jsonPointer, "/temperature");

    const auto portable = ReadWorkspace(WriteWorkspace({profile}, true)).at(0);
    EXPECT_FALSE(portable.rememberSecrets);
    EXPECT_FALSE(portable.autoConnect);
    EXPECT_TRUE(portable.confirmedSubscriptions.empty());
    EXPECT_EQ(portable.subscriptions, profile.subscriptions);
}

TEST(MqttConfig, ValidatesTopicsPayloadsAndProtocolOptions)
{
    EXPECT_TRUE(IsTopic("/temperature/\xc2\xb5" "C"));
    EXPECT_FALSE(IsTopic("plant/+"));
    EXPECT_FALSE(IsTopic(std::string("a\0b", 3)));
    EXPECT_FALSE(IsTopic("\xc0\x80"));
    EXPECT_TRUE(IsFilter("$share/bench/floor/+/#"));
    EXPECT_FALSE(IsFilter("$share//floor/#"));
    EXPECT_FALSE(IsFilter("$share/bench/floor/#/box"));
    EXPECT_FALSE(IsFilter("floor/box+"));
    EXPECT_THROW(Validate(Subscription{"$share/bench/floor/#", "", 0, true, true}, true), std::invalid_argument);
    EXPECT_THROW(Validate(Publish{.topic = "test", .expiry = 32}, false), std::invalid_argument);
    EXPECT_THROW((void)DecodeHex("001122", 2), std::invalid_argument);
    EXPECT_EQ(EncodeHex(DecodeHex("00 .80 \n ff")), "0080ff");
    EXPECT_EQ(WatchValue(R"({"sensor":{"value":1.25}})", "/sensor/value"), 1.25);
    EXPECT_EQ(WatchValue("-273.15", {}), -273.15);
}

TEST(ManagedMqttBroker, AuthenticatesAndRestoresRetainedMessagesAndSessionsAfterShutdown)
{
    const auto executable = Environment("WINDOWSHELPER_MANAGED_MQTT");
    if(executable.empty())
        GTEST_SKIP() << "Supply Mosquitto and test certificates through run_mqtt_broker_tests.py.";

    mqtt::Broker broker;
    BrokerOptions options;
    options.executable = executable;
    const auto directory = std::filesystem::path(Environment("WINDOWSHELPER_MQTT_TEST_RESTART"));
    options.data_directory = directory / "managed data";
    options.anonymous = false;
    options.password_file = directory / "passwd";
    options.acl_file = directory / "topic acl";
    options.certificate = directory / "server.pem";
    options.private_key = directory / "server.key";
    options.listeners.clear();
    const std::array names{"TCP", "TLS", "WS", "WSS"};
    const std::array schemes{"tcp", "ssl", "ws", "wss"};
    std::array<std::string, 4> uris;
    for(std::size_t index = 0; index < names.size(); ++index)
    {
        const auto port_string = Environment((std::string("WINDOWSHELPER_MANAGED_MQTT_") + names[index]).c_str());
        ASSERT_FALSE(port_string.empty());
        const auto port = static_cast<std::uint16_t>(std::stoi(port_string));
        options.listeners.push_back({port, index >= 2, index % 2 != 0});
        uris[index] = std::string(schemes[index]) + "://127.0.0.1:" + port_string + (index >= 2 ? "/mqtt" : "");
    }

    auto await_broker = [&](BrokerState expected)
    {
        const auto deadline = std::chrono::steady_clock::now() + 12s;
        do
        {
            const auto status = broker.Status();
            if(status.state == expected)
                return true;
            if(status.state == BrokerState::Error)
                break;
            std::this_thread::sleep_for(20ms);
        } while(std::chrono::steady_clock::now() < deadline);
        const auto status = broker.Status();
        std::cerr << status.error << '\n';
        for(const auto& line : status.log)
            std::cerr << line << '\n';
        return false;
    };

    broker.Start(options);
    ASSERT_TRUE(await_broker(BrokerState::Running));
    Secrets credentials;
    credentials.password = Environment("WINDOWSHELPER_MQTT_TEST_PASSWORD");
    const auto username = Environment("WINDOWSHELPER_MQTT_TEST_USER");
    for(std::size_t index = 0; index < uris.size(); ++index)
    {
        SCOPED_TRACE(uris[index]);
        auto profile = Broker(uris[index], index != 0);
        profile.username = username;
        const auto topic = "managed/transport/" + profile.id;
        profile.subscriptions.push_back({topic, "", 2});
        Client client(profile, credentials);
        std::vector<Event> events;
        client.Connect();
        ASSERT_TRUE(Await(client, [&] { return client.ConfirmedSubscriptions().size() == 1; }, events));
        for(int qos = 0; qos <= 2; ++qos)
        {
            const auto payload = std::to_string(qos);
            client.Send({.topic = topic, .payload = payload, .qos = qos});
            ASSERT_TRUE(Await(client, [&] { return Seen(events, EventKind::Received, topic, payload); }, events));
        }
        client.Disconnect();
        ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
    }

    std::vector<Event> events;
    {
        Client unauthenticated(Broker(uris.front()), {});
        unauthenticated.Connect();
        ASSERT_TRUE(Await(unauthenticated, [&] { return unauthenticated.GetState() == State::Error; }, events));
    }
    auto profile = Broker(uris.front());
    profile.username = username;
    profile.cleanStart = false;
    profile.sessionExpiry = 120;
    const std::string topic = "managed/persist";
    profile.subscriptions.push_back({topic, "", 2});
    Client client(profile, credentials);
    events.clear();
    client.Connect();
    ASSERT_TRUE(Await(client, [&] { return client.ConfirmedSubscriptions().size() == 1; }, events));
    client.Send({.topic = topic, .payload = "saved", .qos = 2, .retain = true});
    ASSERT_TRUE(Await(client, [&] { return Seen(events, EventKind::Received, topic, "saved"); }, events));
    const auto denied = client.Send({.topic = "forbidden/test", .payload = "denied", .qos = 1});
    ASSERT_TRUE(Await(client, [&]
    {
        return std::ranges::any_of(events, [&](const auto& event)
            { return event.requestId == denied && event.reason == 0x87; });
    }, events));
    client.Disconnect();
    ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
    EXPECT_GE(broker.Status().connections, 5u);
    EXPECT_GE(broker.Status().publishes_received, 13u);
    broker.Stop();
    ASSERT_TRUE(await_broker(BrokerState::Stopped));
    ASSERT_TRUE(std::filesystem::is_regular_file(options.data_directory / "mosquitto.db"));

    broker.Start(options);
    ASSERT_TRUE(await_broker(BrokerState::Running));
    events.clear();
    client.Connect();
    ASSERT_TRUE(Await(client, [&]
    {
        return std::ranges::any_of(events, [](const auto& event) { return event.sessionPresent; });
    }, events));
    auto fresh = Broker(uris.front());
    fresh.username = username;
    fresh.subscriptions.push_back({topic, "", 2});
    Client retained(fresh, credentials);
    events.clear();
    retained.Connect();
    ASSERT_TRUE(Await(retained, [&] { return Seen(events, EventKind::Received, topic, "saved"); }, events));
    broker.Stop();
    EXPECT_TRUE(await_broker(BrokerState::Stopped));
}

TEST(MqttClient, RoundTripsAcrossConfiguredTransports)
{
    bool configured = false;
    for(const char* name : {"TCP", "TLS", "WS", "WSS", "MTLS"})
    {
        const auto uri = Environment((std::string("WINDOWSHELPER_MQTT_TEST_") + name).c_str());
        if(uri.empty())
            continue;
        configured = true;
        for(const bool v5 : {false, true})
        {
            SCOPED_TRACE(uri + (v5 ? " MQTT 5" : " MQTT 3.1.1"));
            auto profile = Broker(uri, v5);
            if(std::string_view(name) == "MTLS")
            {
                profile.clientCertificate = Environment("WINDOWSHELPER_MQTT_TEST_CLIENT_CERT");
                profile.clientKey = Environment("WINDOWSHELPER_MQTT_TEST_CLIENT_KEY");
            }

            const std::string topic = "windowshelper/tests/" + profile.id;
            profile.subscriptions.push_back({topic, "Tests", 2, true, false, v5, 0, v5 ? 33 : 0});
            Secrets credentials;
            if(std::string_view(name) == "WS" || std::string_view(name) == "WSS")
                credentials.webSocketHeaders = {{"X-WindowsHelper-Test", "mqtt"}};
            Client client(profile, credentials);
            std::vector<Event> events;
            client.Connect();
            ASSERT_TRUE(Await(client, [&] { return !client.ConfirmedSubscriptions().empty(); }, events));

            for(int qos = 0; qos <= 2; ++qos)
            {
                Publish message{.topic = topic, .payload = std::string("\0\x80", 2) + std::to_string(qos), .qos = qos};
                if(v5)
                {
                    message.contentType = "application/octet-stream";
                    message.correlationHex = "00fe";
                    message.userProperties = {{"sample", "a"}, {"sample", "b"}};
                    message.expiry = 10;
                }
                const auto id = client.Send(message);
                ASSERT_TRUE(Await(client, [&]
                {
                    return Seen(events, EventKind::Received, topic, message.payload)
                        && std::ranges::any_of(events, [&](const Event& event)
                        {
                            return event.requestId == id && event.result.starts_with(qos == 0 ? "Sent" : "Acknowledged");
                        });
                }, events));
                const auto received = std::ranges::find_if(events, [&](const Event& event)
                    { return event.kind == EventKind::Received && event.payload == message.payload; });
                EXPECT_EQ(received->qos, qos);
                const auto submitted = std::ranges::find_if(events, [&](const Event& event)
                    { return event.requestId == id && event.result == "Submitted"; });
                const auto completed = std::ranges::find_if(events, [&](const Event& event)
                    { return event.requestId == id && event.result.starts_with(qos == 0 ? "Sent" : "Acknowledged"); });
                EXPECT_TRUE(submitted < completed);
                if(v5)
                {
                    EXPECT_EQ(received->correlationHex, "00fe");
                    EXPECT_NE(received->properties.find("application/octet-stream"), std::string::npos);
                }
            }

            client.Disconnect();
            EXPECT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
        }
    }
    if(!configured)
        GTEST_SKIP() << "Set WINDOWSHELPER_MQTT_TEST_TCP or another transport URL to exercise a broker.";
}

TEST(MqttClient, ResumesSessionAndReconcilesRemovedSubscriptions)
{
    const auto uri = Environment("WINDOWSHELPER_MQTT_TEST_TCP");
    if(uri.empty())
        GTEST_SKIP();
    auto profile = Broker(uri);
    profile.cleanStart = false;
    profile.sessionExpiry = 60;
    const auto topic = "windowshelper/session/" + profile.id;
    profile.subscriptions.push_back({topic, "", 1});
    Client client(profile, {});
    std::vector<Event> events;
    client.Connect();
    ASSERT_TRUE(Await(client, [&] { return client.ConfirmedSubscriptions().size() == 1; }, events));

    client.Disconnect();
    ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
    client.SetSubscriptions({});
    events.clear();
    client.Connect();
    ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Online && client.ConfirmedSubscriptions().empty(); }, events));
    EXPECT_TRUE(std::ranges::any_of(events, [](const auto& e) { return e.sessionPresent; }));
    EXPECT_TRUE(std::ranges::any_of(events, [&](const auto& e)
        { return e.topic == topic && e.result.starts_with("Unsubscribed"); }));
    client.Disconnect();
    EXPECT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
}

TEST(MqttClient, ClearsRetainedMessagesAndFlushesQueuedPublishes)
{
    const auto uri = Environment("WINDOWSHELPER_MQTT_TEST_TCP");
    if(uri.empty())
        GTEST_SKIP();
    auto profile = Broker(uri);
    profile.queueMessages = 4;
    const auto topic = "windowshelper/retain/" + profile.id;
    Client publisher(profile, {});
    const auto id = publisher.Send({.topic = topic, .payload = "queued and retained", .qos = 1, .retain = true});
    std::vector<Event> events;
    publisher.Connect();
    ASSERT_TRUE(Await(publisher, [&]
    {
        return std::ranges::any_of(events, [&](const auto& e)
            { return e.requestId == id && e.result.starts_with("Acknowledged"); });
    }, events));
    EXPECT_EQ(publisher.GetCounters().queued, 0U);

    auto subscriberProfile = Broker(uri);
    subscriberProfile.subscriptions.push_back({topic, "", 1});
    Client subscriber(subscriberProfile, {});
    std::vector<Event> received;
    subscriber.Connect();
    ASSERT_TRUE(Await(subscriber, [&] { return Seen(received, EventKind::Received, topic, "queued and retained"); }, received));
    EXPECT_TRUE(std::ranges::any_of(received, [](const auto& e) { return e.kind == EventKind::Received && e.retain; }));

    const auto cleared = publisher.Send({.topic = topic, .qos = 1, .retain = true});
    ASSERT_TRUE(Await(publisher, [&]
    {
        return std::ranges::any_of(events, [&](const auto& e)
            { return e.requestId == cleared && e.result.starts_with("Acknowledged"); });
    }, events));
    ASSERT_TRUE(Await(subscriber, [&] { return Seen(received, EventKind::Received, topic, ""); }, received));
    subscriber.Disconnect();
    ASSERT_TRUE(Await(subscriber, [&] { return subscriber.GetState() == State::Offline; }, received));
    received.clear();
    subscriber.Connect();
    ASSERT_TRUE(Await(subscriber, [&] { return !subscriber.ConfirmedSubscriptions().empty() && subscriber.GetState() == State::Online; }, received));
    std::this_thread::sleep_for(120ms);
    auto later = subscriber.Poll();
    std::ranges::move(later, std::back_inserter(received));
    EXPECT_TRUE(std::ranges::none_of(received, [](const auto& e) { return e.kind == EventKind::Received; }));
    subscriber.Disconnect();
    publisher.Disconnect();
    EXPECT_TRUE(Await(subscriber, [&] { return subscriber.GetState() == State::Offline; }, received));
    EXPECT_TRUE(Await(publisher, [&] { return publisher.GetState() == State::Offline; }, events));
}

TEST(MqttClient, ExpiresOfflinePublishesAndRebuildsExpiredSessions)
{
    const auto uri = Environment("WINDOWSHELPER_MQTT_TEST_TCP");
    if(uri.empty())
        GTEST_SKIP();
    auto profile = Broker(uri);
    profile.cleanStart = false;
    profile.sessionExpiry = 1;
    profile.queueMessages = 1;
    profile.queueExpiry = 1;
    const auto topic = "windowshelper/expiry/" + profile.id;
    profile.subscriptions.push_back({topic, "", 1});
    Client client(profile, {});
    const Publish message{.topic = topic, .payload = "expire"};
    const auto id = client.Send(message);
    EXPECT_THROW((void)client.Send(message), std::runtime_error);
    std::vector<Event> events;
    ASSERT_TRUE(Await(client, [&] { return client.GetCounters().queued == 0; }, events));
    EXPECT_TRUE(std::ranges::any_of(events, [&](const auto& event)
        { return event.requestId == id && event.result == "Expired while offline"; }));
    EXPECT_EQ(client.GetCounters().tx, 0U);
    client.Connect();
    ASSERT_TRUE(Await(client, [&] { return !client.ConfirmedSubscriptions().empty(); }, events));
    client.Disconnect();
    ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
    std::this_thread::sleep_for(3s);
    events.clear();
    client.Connect();
    ASSERT_TRUE(Await(client, [&]
    {
        return client.GetState() == State::Online && !client.ConfirmedSubscriptions().empty();
    }, events));
    EXPECT_TRUE(std::ranges::any_of(events, [](const auto& event)
        { return event.result == "Connected, new session"; }));
    EXPECT_TRUE(std::ranges::any_of(events, [&](const auto& event)
        { return event.topic == topic && event.result.starts_with("Subscribed"); }));
    client.Disconnect();
    EXPECT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
}

TEST(MqttClient, RejectsWrongCredentialsAndUntrustedTls)
{
    bool configured = false;
    const auto auth = Environment("WINDOWSHELPER_MQTT_TEST_AUTH");
    if(!auth.empty())
    {
        configured = true;
        auto profile = Broker(auth);
        profile.username = Environment("WINDOWSHELPER_MQTT_TEST_USER");
        Client denied(profile, {.password = "wrong-password"});
        std::vector<Event> events;
        denied.Connect();
        ASSERT_TRUE(Await(denied, [&] { return denied.GetState() == State::Error; }, events));
        EXPECT_TRUE(std::ranges::any_of(events, [](const auto& e) { return e.reason == 0x86 || e.reason == 0x87; }));

        Client accepted(profile, {.password = Environment("WINDOWSHELPER_MQTT_TEST_PASSWORD")});
        accepted.Connect();
        ASSERT_TRUE(Await(accepted, [&] { return accepted.GetState() == State::Online; }, events));
        accepted.Disconnect();
        EXPECT_TRUE(Await(accepted, [&] { return accepted.GetState() == State::Offline; }, events));
    }
    const auto tls = Environment("WINDOWSHELPER_MQTT_TEST_TLS");
    const auto untrusted = Environment("WINDOWSHELPER_MQTT_TEST_BAD_CA");
    if(!tls.empty() && !untrusted.empty())
    {
        configured = true;
        auto profile = Broker(tls);
        profile.caFile = untrusted;
        Client denied(profile, {});
        std::vector<Event> events;
        denied.Connect();
        ASSERT_TRUE(Await(denied, [&] { return denied.GetState() == State::Error; }, events));
        EXPECT_TRUE(std::ranges::none_of(events, [](const auto& e) { return e.result.starts_with("Connected"); }));
    }
    if(!configured)
        GTEST_SKIP();
}

TEST(MqttClient, ReconnectsAfterRestartAndReappliesSubscriptions)
{
    const auto uri = Environment("WINDOWSHELPER_MQTT_TEST_TCP");
    const auto path = Environment("WINDOWSHELPER_MQTT_TEST_RESTART");
    if(uri.empty() || path.empty())
        GTEST_SKIP();
    auto profile = Broker(uri);
    profile.reconnect = true;
    profile.cleanStart = false;
    profile.sessionExpiry = 60;
    const auto topic = "windowshelper/restart/" + profile.id;
    profile.subscriptions.push_back({topic, "", 1});
    Client client(profile, {});
    std::vector<Event> events;
    client.Connect();
    ASSERT_TRUE(Await(client, [&] { return !client.ConfirmedSubscriptions().empty(); }, events));
    events.clear();
    std::ofstream(std::filesystem::path(path) / "stop").put('\n');
    ASSERT_TRUE(Await(client, [&] { return client.GetState() == State::Retrying; }, events));
    std::ofstream(std::filesystem::path(path) / "start").put('\n');
    ASSERT_TRUE(Await(client, [&]
    {
        return client.GetState() == State::Online && !client.ConfirmedSubscriptions().empty()
            && std::ranges::any_of(events, [](const auto& e) { return e.result == "Connected, new session"; });
    }, events));
    (void)client.Send({.topic = topic, .payload = "after restart", .qos = 1});
    ASSERT_TRUE(Await(client, [&] { return Seen(events, EventKind::Received, topic, "after restart"); }, events));
    client.Disconnect();
    EXPECT_TRUE(Await(client, [&] { return client.GetState() == State::Offline; }, events));
}
}
