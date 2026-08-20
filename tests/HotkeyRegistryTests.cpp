// The global hotkey chain.
//
// The behaviour worth pinning is the one the old if-chain could not guarantee:
// "which keys are reserved" and "which feature handles this press" are answered
// from the same list, so they cannot disagree.

#include "TestFramework.hpp"

#include "HotkeyRegistry.hpp"

#include <string>
#include <vector>

namespace
{
class FakeHandler : public IHotkeyHandler
{
public:
    FakeHandler(std::string key, std::string owner) :
        m_Key(std::move(key)), m_Owner(std::move(owner)) {}

    [[nodiscard]] std::string HotkeyBinding() const override { return m_Key; }
    [[nodiscard]] std::string_view HotkeyOwner() const override { return m_Owner; }
    void OnHotkeyPressed() override { ++presses; }
    [[nodiscard]] bool IsHotkeyEnabled() const override { return enabled; }
    [[nodiscard]] bool HotkeyNeedsUiThread() const override { return needs_ui; }

    int presses = 0;
    bool enabled = true;
    bool needs_ui = false;

private:
    std::string m_Key;
    std::string m_Owner;
};
}

TEST_CASE(TheFirstMatchingHandlerConsumesThePress)
{
    FakeHandler first("G1", "First");
    FakeHandler second("G1", "Second");

    HotkeyRegistry registry;
    registry.Register(first);
    registry.Register(second);

    EXPECT_TRUE(registry.Dispatch("G1"));
    EXPECT_EQ(first.presses, 1);
    EXPECT_EQ(second.presses, 0);
}

TEST_CASE(AnUnboundKeyIsNotConsumed)
{
    FakeHandler handler("G1", "First");

    HotkeyRegistry registry;
    registry.Register(handler);

    EXPECT_TRUE(!registry.Dispatch("G2"));
    EXPECT_EQ(handler.presses, 0);
}

TEST_CASE(AnEmptyKeyMatchesNothingEvenWhenAHandlerHasNoBinding)
{
    /* An unconfigured feature reports an empty binding. Without this, every
       unmapped key press would be swallowed by the first such feature. */
    FakeHandler unconfigured("", "Unconfigured");

    HotkeyRegistry registry;
    registry.Register(unconfigured);

    EXPECT_TRUE(!registry.Dispatch(""));
    EXPECT_EQ(unconfigured.presses, 0);
}

TEST_CASE(ADisabledHandlerDoesNotActButKeepsItsKeyReserved)
{
    FakeHandler handler("G5", "AntiLock");
    handler.enabled = false;

    HotkeyRegistry registry;
    registry.Register(handler);

    EXPECT_TRUE(!registry.Dispatch("G5"));
    EXPECT_EQ(handler.presses, 0);
    EXPECT_EQ(std::string(registry.OwnerOfBinding("G5")), std::string("AntiLock"));
}

TEST_CASE(ReservationAndDispatchReadTheSameList)
{
    FakeHandler screenshot("F12", "PrintScreenSaver");
    FakeHandler launcher("G7", "ScriptLauncher");

    HotkeyRegistry registry;
    registry.Register(screenshot);
    registry.Register(launcher);

    for(const auto& key : { std::string("F12"), std::string("G7") })
    {
        EXPECT_TRUE(!registry.OwnerOfBinding(key).empty());
        EXPECT_TRUE(registry.Dispatch(key));
    }
    EXPECT_TRUE(registry.OwnerOfBinding("G9").empty());
    EXPECT_TRUE(!registry.Dispatch("G9"));
}

TEST_CASE(AUiThreadHandlerIsRunThroughTheMarshaller)
{
    FakeHandler handler("G3", "Panel");
    handler.needs_ui = true;

    std::vector<std::function<void()>> queued;

    HotkeyRegistry registry;
    registry.Register(handler);
    registry.SetUiMarshaller([&queued](std::function<void()> action) { queued.push_back(std::move(action)); });

    EXPECT_TRUE(registry.Dispatch("G3"));
    EXPECT_EQ(handler.presses, 0);  /* deferred, not run inline */
    EXPECT_EQ(static_cast<int>(queued.size()), 1);

    queued.front()();
    EXPECT_EQ(handler.presses, 1);
}

TEST_CASE(WithoutAMarshallerAUiHandlerStillRuns)
{
    /* A headless build has no UI thread to defer to; dropping the action would
       be worse than running it inline. */
    FakeHandler handler("G3", "Panel");
    handler.needs_ui = true;

    HotkeyRegistry registry;
    registry.Register(handler);

    EXPECT_TRUE(registry.Dispatch("G3"));
    EXPECT_EQ(handler.presses, 1);
}

TEST_CASE(ClearingTheRegistryReleasesEveryBinding)
{
    FakeHandler handler("G1", "First");

    HotkeyRegistry registry;
    registry.Register(handler);
    registry.Clear();

    EXPECT_TRUE(!registry.Dispatch("G1"));
    EXPECT_TRUE(registry.OwnerOfBinding("G1").empty());
}
