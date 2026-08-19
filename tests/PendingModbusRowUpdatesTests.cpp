#include <gtest/gtest.h>

#include "PendingModbusRowUpdates.hpp"

#include <chrono>
#include <future>
#include <vector>

using namespace std::chrono_literals;

TEST(PendingModbusRowUpdates, CoalescesRowsUntilGuiConsumesThem)
{
    PendingModbusRowUpdates updates;

    updates.Add({ 7, 2, 7 });
    updates.Add({ 3, 2 });

    EXPECT_EQ(updates.Take(), (std::vector<uint8_t>{ 2, 3, 7 }));
    EXPECT_TRUE(updates.Take().empty());
}

TEST(PendingModbusRowUpdates, WorkerCanFinishAfterGuiStopsConsumingUpdates)
{
    PendingModbusRowUpdates updates;
    auto worker = std::async(std::launch::async, [&]()
        {
            for(std::size_t iteration = 0; iteration < 1000; ++iteration)
                updates.Add({ 1, 4, 9 });
        });

    ASSERT_EQ(worker.wait_for(250ms), std::future_status::ready)
        << "Queuing a grid update must not depend on the GUI event loop";
    worker.get();
    EXPECT_EQ(updates.Take(), (std::vector<uint8_t>{ 1, 4, 9 }));
}

TEST(PendingModbusRowUpdates, ClearDiscardsRowsFromThePreviousDevice)
{
    PendingModbusRowUpdates updates;
    updates.Add({ 1, 4, 9 });

    updates.Clear();

    EXPECT_TRUE(updates.Take().empty());
}


