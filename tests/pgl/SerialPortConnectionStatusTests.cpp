#include <gtest/gtest.h>

#include "SerialPortConnectionStatus.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>

using namespace std::chrono_literals;

TEST(SerialPortConnectionStatus, BusyTransportReturnsCachedStatusWithoutWaiting)
{
    std::mutex transport_mutex;
    SerialPortConnectionStatus cached_status;
    cached_status.Store(SerialPortConnectionState::Connecting);

    std::promise<void> transport_locked;
    std::promise<void> release_transport;
    std::shared_future<void> release_requested = release_transport.get_future().share();
    std::thread transport_thread([&]()
        {
            std::scoped_lock lock(transport_mutex);
            transport_locked.set_value();
            release_requested.wait();
        });

    transport_locked.get_future().wait();
    std::atomic_bool probe_called = false;
    auto status_query = std::async(std::launch::async, [&]()
        {
            return ProbeSerialPortConnectionStatusNonBlocking(transport_mutex, cached_status, [&]()
                {
                    probe_called = true;
                    return SerialPortConnectionState::Connected;
                });
        });

    const std::future_status query_result = status_query.wait_for(250ms);
    release_transport.set_value();
    transport_thread.join();

    ASSERT_EQ(query_result, std::future_status::ready)
        << "A status query must not wait for a connection attempt holding the transport mutex";
    EXPECT_EQ(status_query.get(), SerialPortConnectionState::Connecting);
    EXPECT_FALSE(probe_called.load());
}

TEST(SerialPortConnectionStatus, AvailableTransportRefreshesCachedStatus)
{
    std::mutex transport_mutex;
    SerialPortConnectionStatus cached_status;
    cached_status.Store(SerialPortConnectionState::Connecting);

    const SerialPortConnectionState result = ProbeSerialPortConnectionStatusNonBlocking(
        transport_mutex, cached_status, []() { return SerialPortConnectionState::Error; });

    EXPECT_EQ(result, SerialPortConnectionState::Error);
    EXPECT_EQ(cached_status.Load(), SerialPortConnectionState::Error);
}


