#include "CorsairLighting.hpp"

#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"

#include <algorithm>

#ifdef USE_HIDAPI
#include "platform/HidApiAccess.hpp"
#include "Logger.hpp"

#include <hidapi/hidapi.h>
#include <memory>
#include <optional>
#endif

namespace corsair_lighting
{
namespace
{
#ifdef USE_HIDAPI
using HidDevice = std::unique_ptr<hid_device, decltype(&hid_close)>;

bool Send(hid_device* device, const Report& report)
{
    return hid_write(device, report.data(), report.size()) == static_cast<int>(report.size());
}

HidDevice OpenK95(bool& found)
{
    const std::lock_guard lock(platform::hidApiDiscoveryMutex);
    const std::unique_ptr<hid_device_info, decltype(&hid_free_enumeration)> devices(
        hid_enumerate(0x1b1c, 0x1b11), hid_free_enumeration);
    for(auto* device = devices.get(); device != nullptr; device = device->next)
    {
        // Dedicated command collection. The G-key and typing collections are separate.
        if(device->usage_page == 0xffc2 && device->usage == 4)
        {
            found = true;
            if(auto* handle = hid_open_path(device->path))
                return HidDevice(handle, hid_close);
        }
    }
    return HidDevice(nullptr, hid_close);
}
#endif
}

double Controller::PhaseAt(Clock::time_point now) const
{
    // At the midpoint, one full color cycle takes four seconds.
    return m_phase + std::chrono::duration<double>(now - m_phaseTime).count() * m_options.speed / 200.0;
}

void Controller::SetOptions(Options options)
{
    options.speed = std::clamp(options.speed, 1, 200);
    options.brightness = std::clamp(options.brightness, 0, 100);
    options.width = std::clamp(options.width, 25, 200);
    options.density = std::clamp(options.density, 0, 100);
    options.saturation = std::clamp(options.saturation, 0, 100);

    const std::lock_guard lock(m_mutex);
    if(options == m_options)
        return;
    const auto now = Clock::now();
    m_phase = PhaseAt(now);
    m_phaseTime = now;
    m_options = options;
#ifdef USE_HIDAPI
    if(options.enabled && !m_worker.joinable())
        m_worker = std::jthread([this](std::stop_token stop) { Run(stop); });
#endif
    m_changed.notify_all();
}

Options Controller::GetOptions() const
{
    const std::lock_guard lock(m_mutex);
    return m_options;
}

void Controller::StartConfiguredEffect()
{
    auto options = GetOptions();
    options.enabled = options.startOnLaunch;
    SetOptions(options);
}

Frame Controller::RenderPreview() const
{
    Options options;
    double phase;
    {
        const std::lock_guard lock(m_mutex);
        options = m_options;
        phase = PhaseAt(Clock::now());
    }
    return Render(options, phase);
}

Status Controller::GetStatus() const
{
#ifdef USE_HIDAPI
    return GetOptions().enabled ? m_status.load() : Status::Disabled;
#else
    return Status::Unavailable;
#endif
}

void Controller::LoadSettings(SettingsReader& reader)
{
    Options options;
    options.enabled = GetOptions().enabled;
    if(const auto section = reader.OptionalSection(SettingsSection()))
    {
        options.startOnLaunch = section->get<int>("Enable", 0) != 0;
        options.effect = static_cast<Effect>(std::clamp(section->get<int>("Effect", 0), 0,
            static_cast<int>(Effect::StaticRainbow)));
        options.direction = static_cast<Direction>(std::clamp(section->get<int>("Direction", 0), 0,
            static_cast<int>(Direction::Up)));
        options.layout = static_cast<Layout>(std::clamp(section->get<int>("Layout", 0), 0,
            static_cast<int>(Layout::Jis)));
        options.speed = section->get("Speed", options.speed);
        options.brightness = section->get("Brightness", options.brightness);
        options.width = section->get("Width", options.width);
        options.density = section->get("Density", options.density);
        options.saturation = section->get("Saturation", options.saturation);
        options.first = utils::UnpackRgb(section->get("Color1", utils::PackRgb(options.first)), options.first);
        options.second = utils::UnpackRgb(section->get("Color2", utils::PackRgb(options.second)), options.second);
        options.keyColors = ParseKeyColors(section->get<std::string>("KeyColors", ""));
    }
    SetOptions(options);
}

void Controller::SaveSettings(std::ostream& out) const
{
    const auto options = GetOptions();
    SettingsWriter(out, SettingsSection())
        .Comment("Start the selected effect when WindowsHelper launches.")
        .Key("Enable", options.startOnLaunch)
        .Comment("Effects: 0 Rainbow, 1 Color wave, 2 Breathing, 3 Sparkle, 4 Solid, 5 Static rainbow")
        .Key("Effect", static_cast<int>(options.effect))
        .Comment("Directions: 0 Right, 1 Left, 2 Down, 3 Up")
        .Key("Direction", static_cast<int>(options.direction))
        .Comment("Preview layout: 0 ANSI, 1 ISO, 2 JIS")
        .Key("Layout", static_cast<int>(options.layout))
        .Key("Speed", options.speed)
        .Key("Brightness", options.brightness)
        .Key("Width", options.width)
        .Key("Density", options.density)
        .Key("Saturation", options.saturation)
        .Key("Color1", utils::PackRgb(options.first))
        .Key("Color2", utils::PackRgb(options.second))
        .Key("KeyColors", FormatKeyColors(options.keyColors))
        .Blank();
}

#ifdef USE_HIDAPI
void Controller::Run(std::stop_token stop)
{
    using namespace std::chrono_literals;
    HidDevice device(nullptr, hid_close);
    std::optional<Reports> lastFrame;
    Clock::time_point lastWrite{};
    const auto release = [&]
    {
        if(device)
        {
            // The K95 may require a second hardware-mode command to restore its onboard profile.
            if(Send(device.get(), K95LightingMode(false)))
            {
                std::this_thread::sleep_for(30ms);
                Send(device.get(), K95LightingMode(false));
            }
        }
        device.reset();
        lastFrame.reset();
        m_instanceLock.Release();
    };
    bool inUseReported = false;

    while(!stop.stop_requested())
    {
        const auto started = Clock::now();
        Options options;
        double phase;
        {
            const std::lock_guard lock(m_mutex);
            options = m_options;
            phase = PhaseAt(Clock::now());
        }
        if(!options.enabled)
        {
            release();
            m_status = Status::Connecting;
            std::unique_lock lock(m_mutex);
            m_changed.wait(lock, stop, [this] { return m_options.enabled; });
            continue;
        }

        if(!device)
        {
            // Retried quietly, so lighting starts here once the other instance exits.
            if(const auto claim = m_instanceLock.Acquire(); claim != platform::InstanceDeviceLock::Result::Acquired)
            {
                if(!inUseReported)
                {
                    LOG(LogLevel::Error, claim == platform::InstanceDeviceLock::Result::InUse
                        ? "Corsair keyboard lighting HID is already used by another WindowsHelper instance"
                        : "Corsair keyboard lighting HID: cannot create the instance lock");
                    inUseReported = true;
                }
                m_status = Status::InUse;
                std::unique_lock lock(m_mutex);
                m_changed.wait_for(lock, stop, 1500ms, [this] { return !m_options.enabled; });
                continue;
            }
            inUseReported = false;

            bool found = false;
            device = OpenK95(found);
            if(device && !Send(device.get(), K95LightingMode(true)))
            {
                release();
                m_status = Status::WriteFailed;
            }
            else if(!device)
            {
                m_status = found ? Status::OpenFailed : Status::Missing;
                m_instanceLock.Release();
            }

            std::unique_lock lock(m_mutex);
            const auto delay = device ? 30ms : 1500ms;
            m_changed.wait_for(lock, stop, delay, [this] { return !m_options.enabled; });
            continue;
        }

        const Reports reports = EncodeK95Frame(Render(options, phase));
        auto delay = IsStatic(options.effect) ? 1000ms : 33ms;
        const auto send = [handle = device.get()](const Report& report) { return Send(handle, report); };
        // Refresh unchanged frames periodically to detect unplugging even on a solid effect.
        if(reports != lastFrame || started - lastWrite >= 1s)
        {
            if(std::ranges::all_of(reports, send))
            {
                lastFrame = reports;
                lastWrite = started;
                m_status = Status::Active;
            }
            else
            {
                release();
                m_status = Status::WriteFailed;
                delay = 1500ms;
            }
        }

        std::unique_lock lock(m_mutex);
        m_changed.wait_until(lock, stop, started + delay, [this, &options] { return m_options != options; });
    }
    release();
}
#endif
}
