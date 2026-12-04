#pragma once

#include <mutex>
#include <string>

namespace platform
{
// !\brief Claims a physical device for this WindowsHelper process.
//
// Two running instances must not drive the same HID device: both would read
// the same G-key reports and fire every macro twice, or fight over the
// lighting. The claim is a named mutex in the session namespace that lives as
// long as this object holds it; another instance sees that the name already
// exists and leaves the device alone. Windows destroys the mutex when its
// owner exits, even after a crash, so a stale claim cannot outlive a process.
//
// Elsewhere every claim succeeds - there is nothing to share a device with.
class InstanceDeviceLock
{
public:
    enum class Result { Acquired, InUse, Failed };

    // !\param name Mutex name, e.g. L"Local\\WindowsHelper.CorsairHid"
    explicit InstanceDeviceLock(std::wstring name);
    ~InstanceDeviceLock();
    InstanceDeviceLock(const InstanceDeviceLock&) = delete;
    InstanceDeviceLock& operator=(const InstanceDeviceLock&) = delete;

    // !\brief Claim the device; does nothing when this object already holds it
    // !\return InUse when another holder exists, Failed when the mutex could not be created
    Result Acquire();

    // !\brief Give the device up for other instances
    void Release();

    [[nodiscard]] bool IsHeld() const;

private:
    const std::wstring m_name;
    mutable std::mutex m_mutex;
    void* m_handle = nullptr;
};
}
