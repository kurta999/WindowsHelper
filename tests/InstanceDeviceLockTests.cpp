#include "TestFramework.hpp"

#include "platform/InstanceDeviceLock.hpp"

#include <string>

namespace
{
std::wstring UniqueName()
{
    static int counter = 0;
    return L"Local\\WindowsHelper.Tests.InstanceDeviceLock." + std::to_wstring(++counter);
}
}

TEST_CASE(InstanceDeviceLockIsExclusiveUntilReleased)
{
    const auto name = UniqueName();
    platform::InstanceDeviceLock first(name);
    platform::InstanceDeviceLock second(name);

    EXPECT_TRUE(first.Acquire() == platform::InstanceDeviceLock::Result::Acquired);
    EXPECT_TRUE(first.IsHeld());
    EXPECT_TRUE(first.Acquire() == platform::InstanceDeviceLock::Result::Acquired);
#ifdef _WIN32
    EXPECT_TRUE(second.Acquire() == platform::InstanceDeviceLock::Result::InUse);
    EXPECT_FALSE(second.IsHeld());
#endif

    first.Release();
    EXPECT_FALSE(first.IsHeld());
    EXPECT_TRUE(second.Acquire() == platform::InstanceDeviceLock::Result::Acquired);
}

TEST_CASE(InstanceDeviceLockReleasesItsClaimOnDestruction)
{
    const auto name = UniqueName();
    {
        platform::InstanceDeviceLock scoped(name);
        EXPECT_TRUE(scoped.Acquire() == platform::InstanceDeviceLock::Result::Acquired);
    }
    platform::InstanceDeviceLock next(name);
    EXPECT_TRUE(next.Acquire() == platform::InstanceDeviceLock::Result::Acquired);
}
