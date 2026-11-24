#pragma once

#include "MqttConfig.hpp"

#include <memory>

namespace mqtt
{
enum class State { Offline, Connecting, Online, Retrying, Disconnecting, Error };
enum class EventKind { Connection, Received, Published, Subscription };

struct Event
{
    std::chrono::system_clock::time_point timestamp = std::chrono::system_clock::now();
    EventKind kind = EventKind::Connection;
    std::string topic{};
    std::string payload{};
    std::size_t payloadSize = 0;
    std::string properties{};
    std::string result{};
    std::string requestId{};
    std::string correlationHex{};
    int qos = -1;
    int reason = -1;
    bool retain = false;
    bool duplicate = false;
    bool sessionPresent = false;
};

struct Counters
{
    std::uint64_t rx = 0;
    std::uint64_t tx = 0;
    std::uint64_t dropped = 0;
    std::size_t queued = 0;
};

// Owned and driven by one thread. Paho callbacks copy data into a private mailbox.
class Client
{
public:
    Client(Profile profile, Secrets secrets);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void Connect();
    void Disconnect();
    void SetSubscriptions(std::vector<Subscription> subscriptions);
    std::string Send(Publish message);
    [[nodiscard]] std::vector<Event> Poll();
    [[nodiscard]] State GetState() const;
    [[nodiscard]] Counters GetCounters() const;
    [[nodiscard]] const std::vector<Subscription>& ConfirmedSubscriptions() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
