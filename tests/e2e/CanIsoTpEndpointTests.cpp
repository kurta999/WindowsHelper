#include "pch_core.hpp"

#include "CanIsoTpEndpoint.hpp"

#include <gtest/gtest.h>
#include <future>

#include <thread>
#include <vector>

/* The ISO-TP link had no test that did not also need a serial port, a bus
   simulator and a CAN entry handler, because it was five members of one. */

namespace
{
class RecordingTransport final : public ICanTransport
{
public:
    struct Frame
    {
        std::uint32_t id;
        std::vector<std::uint8_t> data;
    };

    void Send(std::uint32_t frame_id, std::span<const std::uint8_t> data) override
    {
        sent.push_back({ frame_id, { data.begin(), data.end() } });
        if(sent.size() == 1 && on_first_send)
            on_first_send();
    }

    void SetListener(ICanTransportListener*) noexcept override {}

    std::vector<Frame> sent;
    std::function<void()> on_first_send;
};

class SteppableClock final : public IClock
{
public:
    [[nodiscard]] TimePoint Now() const noexcept override { return m_Now; }
    void Advance(std::chrono::milliseconds by) { m_Now += by; }

private:
    TimePoint m_Now{};
};

constexpr std::uint32_t kRequestId = 0x8AB;
}

TEST(CanIsoTpEndpointTest, TheLinkHoldsThisSoTheObjectCannotBeCopiedOrMoved)
{
    /* isotp_set_callbacks stores `this`. A copy or a move would leave the link
       pointing at the address it was initialised at, and the first callback
       after that would read a dead object. CanEntryHandler holds one by value,
       where this held by accident rather than by statement. */
    static_assert(!std::is_copy_constructible_v<CanIsoTpEndpoint>);
    static_assert(!std::is_copy_assignable_v<CanIsoTpEndpoint>);
    static_assert(!std::is_move_constructible_v<CanIsoTpEndpoint>);
    static_assert(!std::is_move_assignable_v<CanIsoTpEndpoint>);
    SUCCEED();
}

TEST(CanIsoTpEndpointTest, AShortMessageGoesOutAsOneFrameOnTheRequestIdentifier)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    const std::vector<std::uint8_t> request{ 0x22, 0x12, 0x34 };
    endpoint.Send(kRequestId, request.data(), static_cast<std::uint16_t>(request.size()));

    ASSERT_EQ(transport.sent.size(), 1u);
    EXPECT_EQ(transport.sent[0].id, kRequestId);
    /* Single frame: high nibble 0 for the type, low nibble the length. */
    ASSERT_FALSE(transport.sent[0].data.empty());
    EXPECT_EQ(transport.sent[0].data[0], 0x03);
}

TEST(CanIsoTpEndpointTest, TheRequestIdentifierCanBeChangedAfterConstruction)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    endpoint.SetRequestId(0x700);
    const std::vector<std::uint8_t> request{ 0x3E, 0x00 };
    endpoint.Send(0x700, request.data(), static_cast<std::uint16_t>(request.size()));

    ASSERT_EQ(transport.sent.size(), 1u);
    EXPECT_EQ(transport.sent[0].id, 0x700u);
}

TEST(CanIsoTpEndpointTest, TheResponseIdentifierDefaultsAndRoundTrips)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    EXPECT_EQ(endpoint.ResponseId(), 0x7DAu);
    endpoint.SetResponseId(0x7E8);
    EXPECT_EQ(endpoint.ResponseId(), 0x7E8u);
}

TEST(CanIsoTpEndpointTest, ABlockingSendWaitsForFlowControlAndUsesTheSelectedAddress)
{
    using namespace std::chrono_literals;
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);
    const auto previous = endpoint.ExchangeAddresses({ 0x700, 0x708 });
    EXPECT_EQ(previous.request, kRequestId);
    EXPECT_EQ(endpoint.ResponseId(), 0x708u);

    std::promise<void> first_sent;
    transport.on_first_send = [&] { first_sent.set_value(); };
    std::promise<bool> completed;
    auto result = completed.get_future();
    const std::array<std::uint8_t, 8> payload{ 1, 2, 3, 4, 5, 6, 7, 8 };
    std::jthread worker([&](std::stop_token stop)
    {
        completed.set_value(endpoint.SendAndWait(0x700, payload, stop));
    });
    ASSERT_EQ(first_sent.get_future().wait_for(2s), std::future_status::ready);
    EXPECT_EQ(result.wait_for(0ms), std::future_status::timeout);

    const std::uint8_t flow_control[] = { 0x30, 0x00, 0x00 };
    (void)endpoint.OnCanFrame(flow_control, sizeof(flow_control));
    clock.Advance(1ms);
    endpoint.Poll();
    ASSERT_EQ(result.wait_for(2s), std::future_status::ready);
    EXPECT_TRUE(result.get());
    worker.join();

    ASSERT_EQ(transport.sent.size(), 2u);
    EXPECT_EQ(transport.sent[0].id, 0x700u);
    EXPECT_EQ(transport.sent[1].id, 0x700u);
    (void)endpoint.ExchangeAddresses(previous);
    EXPECT_EQ(endpoint.ResponseId(), previous.response);
}

TEST(CanIsoTpEndpointTest, CancellingAnOutstandingSendReleasesTheLink)
{
    using namespace std::chrono_literals;
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);
    std::promise<void> first_sent;
    transport.on_first_send = [&] { first_sent.set_value(); };
    bool completed = false;
    const std::array<std::uint8_t, 8> payload{};
    std::jthread worker([&](std::stop_token stop)
    {
        completed = endpoint.SendAndWait(kRequestId, payload, stop);
    });
    ASSERT_EQ(first_sent.get_future().wait_for(2s), std::future_status::ready);
    worker.request_stop();
    worker.join();

    EXPECT_FALSE(completed);
    EXPECT_TRUE(endpoint.SendAndWait(kRequestId, std::span(payload).first(1), {}));
    EXPECT_EQ(transport.sent.size(), 2u);
}

TEST(CanIsoTpEndpointTest, ASingleFrameArrivingIsReassembledAndRecorded)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    /* A single frame carrying three bytes of payload. */
    const std::uint8_t frame[] = { 0x03, 0x62, 0x12, 0x34, 0x00, 0x00, 0x00, 0x00 };
    const auto message = endpoint.OnCanFrame(frame, sizeof(frame));

    ASSERT_TRUE(message.has_value());
    ASSERT_EQ(message->size(), 3u);
    EXPECT_EQ((*message)[0], 0x62);
    EXPECT_EQ((*message)[1], 0x12);
    EXPECT_EQ((*message)[2], 0x34);
}

TEST(CanIsoTpEndpointTest, AFrameThatCompletesNothingYieldsNothing)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    /* A first frame announcing twenty bytes: the message is not complete, so
       there is nothing to hand back yet. */
    const std::uint8_t first[] = { 0x10, 0x14, 0x62, 0x12, 0x34, 0x01, 0x02, 0x03 };
    EXPECT_FALSE(endpoint.OnCanFrame(first, sizeof(first)).has_value());
}

TEST(CanIsoTpEndpointTest, TakingTheReceivedFramesAlsoClearsThem)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    const std::uint8_t frame[] = { 0x02, 0x50, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ASSERT_TRUE(endpoint.OnCanFrame(frame, sizeof(frame)).has_value());

    const auto taken = endpoint.TakeReceivedFrames();
    ASSERT_EQ(taken.size(), 1u);
    EXPECT_EQ(taken[0], std::string("\x50\x03", 2));

    EXPECT_TRUE(endpoint.TakeReceivedFrames().empty())
        << "taking has to clear, or the raw UDS dialog shows an older answer again";
}

TEST(CanIsoTpEndpointTest, ClearingDropsWhatWasReceived)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    const std::uint8_t frame[] = { 0x02, 0x50, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ASSERT_TRUE(endpoint.OnCanFrame(frame, sizeof(frame)).has_value());

    endpoint.ClearReceivedFrames();
    EXPECT_TRUE(endpoint.TakeReceivedFrames().empty());
}

TEST(CanIsoTpEndpointTest, TimeSinceTheLastMessageIsMeasuredFromWhenItCompleted)
{
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    clock.Advance(std::chrono::milliseconds(5000));
    const std::uint8_t frame[] = { 0x02, 0x50, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ASSERT_TRUE(endpoint.OnCanFrame(frame, sizeof(frame)).has_value());

    EXPECT_EQ(endpoint.MillisecondsSinceLastFrame(), 0u);
    clock.Advance(std::chrono::milliseconds(750));
    EXPECT_EQ(endpoint.MillisecondsSinceLastFrame(), 750u);
}

TEST(CanIsoTpEndpointTest, SendingFromAnotherThreadWhilePollingDoesNotRaceTheLink)
{
    /* Send took no lock at all: it was reached from DidHandler and from a
       std::async in the raw UDS dialog while the worker thread polled the same
       link. This does not prove the absence of a race, but it does exercise
       the two paths against each other, which nothing did before. */
    RecordingTransport transport;
    SteppableClock clock;
    CanIsoTpEndpoint endpoint(transport, clock, kRequestId);

    std::atomic<bool> stop{ false };
    std::thread poller([&]
    {
        while(!stop.load(std::memory_order_relaxed))
            endpoint.Poll();
    });

    const std::vector<std::uint8_t> request{ 0x22, 0x12, 0x34 };
    for(int i = 0; i < 200; ++i)
        endpoint.Send(kRequestId, request.data(), static_cast<std::uint16_t>(request.size()));

    stop.store(true, std::memory_order_relaxed);
    poller.join();

    EXPECT_FALSE(transport.sent.empty());
}
