#include "InstanceDeviceLock.hpp"

#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace platform
{
InstanceDeviceLock::InstanceDeviceLock(std::wstring name)
    : m_name(std::move(name))
{
}

InstanceDeviceLock::~InstanceDeviceLock()
{
    Release();
}

InstanceDeviceLock::Result InstanceDeviceLock::Acquire()
{
    const std::lock_guard lock(m_mutex);
    if(m_handle != nullptr)
        return Result::Acquired;
#ifdef _WIN32
    /* Existence is the claim, so ownership (and its thread affinity) is not
       needed: the handle is held by whichever worker thread uses the device. */
    HANDLE handle = CreateMutexW(nullptr, FALSE, m_name.c_str());
    if(handle == nullptr)
        return GetLastError() == ERROR_ACCESS_DENIED ? Result::InUse : Result::Failed;
    if(GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(handle);
        return Result::InUse;
    }
    m_handle = handle;
#else
    m_handle = this;
#endif
    return Result::Acquired;
}

void InstanceDeviceLock::Release()
{
    const std::lock_guard lock(m_mutex);
#ifdef _WIN32
    if(m_handle != nullptr)
        CloseHandle(static_cast<HANDLE>(m_handle));
#endif
    m_handle = nullptr;
}

bool InstanceDeviceLock::IsHeld() const
{
    const std::lock_guard lock(m_mutex);
    return m_handle != nullptr;
}
}
