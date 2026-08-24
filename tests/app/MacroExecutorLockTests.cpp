#include "pch.hpp"

#include "CustomMacro.hpp"
#include "MacroKeyFrame.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

/* executor_mtx guards the pressed_keys accumulator, which the keypad's serial
   thread and the Corsair HID thread both write. It used to be held across the
   macro run as well, and a macro's actions include DELAY[] sleeps of up to
   several seconds and CreateProcess - so a keypress arriving from one device
   waited for a macro started from the other. */

namespace
{
// !\brief A macro action that blocks in Execute until the test lets it finish.
class BlockingAction final : public IKey
{
public:
    [[nodiscard]] std::unique_ptr<IKey> Clone() const override
    {
        return std::make_unique<BlockingAction>();
    }

    void Execute(const MacroContext&) override
    {
        {
            std::scoped_lock lock(m_Mutex);
            m_Running = true;
        }
        m_Started.notify_all();

        std::unique_lock lock(m_Mutex);
        m_Release.wait(lock, [this] { return m_Released; });
    }

    [[nodiscard]] std::string GenerateText(TextFormat) const override { return "BLOCK[]"; }
    [[nodiscard]] const char* GetName() const override { return "BlockingAction"; }

    // !\brief Wait until Execute has been entered.
    [[nodiscard]] bool WaitUntilRunning(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_Mutex);
        return m_Started.wait_for(lock, timeout, [this] { return m_Running; });
    }

    void Release()
    {
        {
            std::scoped_lock lock(m_Mutex);
            m_Released = true;
        }
        m_Release.notify_all();
    }

private:
    /* Its own mutex: nothing here touches the macro engine's. */
    std::mutex m_Mutex;
    std::condition_variable m_Started;
    std::condition_variable m_Release;
    bool m_Running = false;
    bool m_Released = false;
};

// !\brief A CustomMacro with `key` bound to `action`, globally.
void BindGlobally(CustomMacro& macro, const std::string& key, std::unique_ptr<IKey> action)
{
    auto profile = std::make_unique<MacroAppProfile>();
    profile->key_vec[key].push_back(std::move(action));
    profile->flags[key] = MacroFlags::None;
    profile->bind_name[key] = "test macro";
    macro.AddMacroProfile(std::move(profile));
}
}

TEST(MacroExecutorLockTest, AKeypressIsNotBlockedByAMacroAlreadyRunning)
{
    CustomMacro macro;
    auto* blocking = new BlockingAction();
    BindGlobally(macro, "F1", std::unique_ptr<IKey>(blocking));

    /* One thread starts the slow macro and sits inside it. */
    std::thread runner([&macro] { macro.SimulateKeypress("F1", true); });

    ASSERT_TRUE(blocking->WaitUntilRunning(std::chrono::seconds(5)))
        << "the macro never started";

    /* With the macro still running, a second keypress has to get through. F2 is
       bound to nothing, so this is a lookup and a return - unless it is waiting
       on the lock the running macro used to hold. */
    std::atomic<bool> second_press_returned{ false };
    std::thread presser([&macro, &second_press_returned]
    {
        macro.SimulateKeypress("F2", true);
        second_press_returned.store(true, std::memory_order_release);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while(!second_press_returned.load(std::memory_order_acquire)
        && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    const bool got_through = second_press_returned.load(std::memory_order_acquire);

    blocking->Release();
    presser.join();
    runner.join();

    EXPECT_TRUE(got_through)
        << "the second keypress waited for the running macro to finish";
}

TEST(MacroExecutorLockTest, KeypadFramesKeepArrivingWhileAMacroRuns)
{
    /* Same property through the path that actually accumulates: the serial
       thread's frames must not queue up behind a macro run. */
    CustomMacro macro;
    auto* blocking = new BlockingAction();
    BindGlobally(macro, "F1", std::unique_ptr<IKey>(blocking));

    std::thread runner([&macro] { macro.SimulateKeypress("F1", true); });
    ASSERT_TRUE(blocking->WaitUntilRunning(std::chrono::seconds(5)))
        << "the macro never started";

    std::atomic<bool> frame_handled{ false };
    std::thread feeder([&macro, &frame_handled]
    {
        /* A frame of the right length, so that it reaches the accumulator. Its
           CRC is wrong, and that is checked inside the critical section - so
           this takes the lock, fails, and returns. A short frame is rejected on
           length before the lock is taken and would prove nothing. */
        const std::string frame(macro_key_frame::frame_size, '\x01');
        macro.OnKeypadData(frame);
        frame_handled.store(true, std::memory_order_release);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while(!frame_handled.load(std::memory_order_acquire)
        && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    const bool got_through = frame_handled.load(std::memory_order_acquire);

    blocking->Release();
    feeder.join();
    runner.join();

    EXPECT_TRUE(got_through) << "a keypad frame waited for the running macro";
}

TEST(MacroExecutorLockTest, AMacroThatPressesAnotherKeyDoesNotDeadlockOnItself)
{
    /* The macro engine reaches the alarm handler, which arms alarms by calling
       back in through SimulateKeypress. Under the old locking that was a
       self-deadlock on a non-recursive mutex, held off only by a flag. */
    class ReentrantAction final : public IKey
    {
    public:
        CustomMacro* macro = nullptr;
        bool called_back = false;

        [[nodiscard]] std::unique_ptr<IKey> Clone() const override
        {
            return std::make_unique<ReentrantAction>(*this);
        }

        void Execute(const MacroContext&) override
        {
            macro->SimulateKeypress("F9", true);  /* bound to nothing */
            called_back = true;
        }

        [[nodiscard]] std::string GenerateText(TextFormat) const override { return "REENTER[]"; }
        [[nodiscard]] const char* GetName() const override { return "ReentrantAction"; }
    };

    CustomMacro macro;
    auto* reentrant = new ReentrantAction();
    reentrant->macro = &macro;
    BindGlobally(macro, "F1", std::unique_ptr<IKey>(reentrant));

    macro.SimulateKeypress("F1", true);  /* deadlocks if the run holds the lock */

    EXPECT_TRUE(reentrant->called_back);
}
