#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mqtt
{
enum class BrokerState { Stopped, Starting, Running, Stopping, Error };

struct BrokerListener
{
    std::uint16_t port;
    bool websockets;
    bool tls;
};

struct BrokerOptions
{
    std::filesystem::path executable;
    std::filesystem::path data_directory;
    std::string address = "127.0.0.1";
    std::vector<BrokerListener> listeners{{1883, false, false}};
    bool anonymous = true;
    bool persistence = true;
    std::filesystem::path password_file;
    std::filesystem::path acl_file;
    std::filesystem::path certificate;
    std::filesystem::path private_key;
    unsigned max_connections = 64;
    unsigned max_packet_size = 1048576;
    unsigned max_queued_messages = 100;
};

struct BrokerStatus
{
    BrokerState state = BrokerState::Stopped;
    std::string error;
    std::uint64_t connections = 0;
    std::uint64_t publishes_received = 0;
    std::uint64_t publishes_sent = 0;
    std::deque<std::string> log;
};

[[nodiscard]] std::string BrokerConfiguration(const BrokerOptions& options);

class Broker
{
public:
    ~Broker();
    Broker(const Broker&) = delete;
    Broker& operator=(const Broker&) = delete;
    Broker() = default;

    // Called by the owner thread. Startup itself runs off the UI thread.
    void Start(BrokerOptions options);
    void RequestStop();
    void Stop();
    [[nodiscard]] BrokerStatus Status() const;

private:
    void Run(std::stop_token stop, const BrokerOptions& options, const std::string& config);
    void Log(std::string line);

    mutable std::mutex m_mutex;
    BrokerStatus m_status;
    std::jthread m_worker;
};
}
