#include "RazerMouse.hpp"

#include "Logger.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"
#include "interface/IKeySink.hpp"

#include <chrono>

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef USE_HIDAPI
#include "platform/HidApiAccess.hpp"
#include <hidapi/hidapi.h>
#include <memory>
#endif

namespace razer_mouse
{
namespace
{
#ifdef USE_HIDAPI
using HidDevice = std::unique_ptr<hid_device, decltype(&hid_close)>;

HidDevice OpenMouse(bool& found)
{
    const std::lock_guard lock(platform::hidApiDiscoveryMutex);
    const std::unique_ptr<hid_device_info, decltype(&hid_free_enumeration)> list(
        hid_enumerate(Vendor, DeathAdderElite), hid_free_enumeration);
    for(auto* device = list.get(); device; device = device->next)
    {
        if(device->interface_number == 0 && device->usage_page == 1 && device->usage == 2)
        {
            found = true;
            if(auto* handle = hid_open_path(device->path))
                return HidDevice(handle, hid_close);
        }
    }
    return HidDevice(nullptr, hid_close);
}

bool Send(hid_device* device, const Report& command)
{
    using namespace std::chrono_literals;
    for(int attempt = 0; attempt < 3; ++attempt)
    {
        if(hid_send_feature_report(device, command.data(), command.size()) != static_cast<int>(command.size()))
            return false;
        std::this_thread::sleep_for(5ms);
        Report response{};
        if(hid_get_feature_report(device, response.data(), response.size()) != static_cast<int>(response.size()) ||
            !IsResponse(command, response))
            return false;
        if(response[1] != 1)
            return response[1] == 2;
    }
    return false;
}

Status Apply(hid_device* device, const Lighting& lighting)
{
    // The firmware's spectrum effect accepts no color. Drive it with volatile color updates.
    const auto effect = lighting.effect == Effect::Spectrum ? Effect::Static : lighting.effect;
    for(std::size_t i = 0; i < Zones.size(); ++i)
    {
        const Zone zone = Zones[i];
        if(!Send(device, EffectReport(zone, effect, lighting.ColorAt(i), lighting.reactiveDuration)) ||
            (effect != Effect::Off && !Send(device, BrightnessReport(zone, lighting.brightness))))
            return Status::Failed;
    }
    return Status::Applied;
}

bool UpdateSpectrum(hid_device* device, const Lighting& lighting, unsigned degrees)
{
    for(std::size_t i = 0; i < Zones.size(); ++i)
    {
        if(lighting.Cycles(i) &&
            !Send(device, EffectReport(Zones[i], Effect::Static, lighting.ColorAt(i, degrees), lighting.reactiveDuration)))
            return false;
    }
    return true;
}
#endif
}

Controller::Controller()
{
#ifdef USE_HIDAPI
    m_status = Status::Ready;
#endif
}

bool Controller::ClaimDevice()
{
    const auto claim = m_instanceLock.Acquire();
    if(claim == platform::InstanceDeviceLock::Result::Acquired)
        return true;
    if(!m_inUseReported.exchange(true))
        LOG(LogLevel::Error, claim == platform::InstanceDeviceLock::Result::InUse
            ? "Razer mouse HID is already used by another WindowsHelper instance"
            : "Razer mouse HID: cannot create the instance lock");
    return false;
}

void Controller::SetOptions(Options options)
{
    options.lighting.brightness = std::clamp(options.lighting.brightness, 0, 100);
    options.lighting.reactiveDuration = std::clamp(options.lighting.reactiveDuration, 1, 3);
    const std::lock_guard lock(m_lightingMutex);
    if(m_options.lighting != options.lighting && m_status == Status::Applied)
        m_status = Status::Ready;
    m_options = options;
}

void Controller::LoadSettings(SettingsReader& reader)
{
    Options options;
    if(const auto section = reader.OptionalSection(SettingsSection()))
    {
        options.startOnLaunch = section->get("StartOnLaunch", 0) != 0;
        options.macrosEnabled = section->get("EnableMacros", 0) != 0;
        options.lighting.effect = static_cast<Effect>(std::clamp(section->get("Effect", 0), 0,
            static_cast<int>(Effect::Off)));
        options.lighting.brightness = section->get("Brightness", options.lighting.brightness);
        options.lighting.reactiveDuration = section->get("ReactiveDuration", options.lighting.reactiveDuration);
        for(std::size_t i = 0; i < Zones.size(); ++i)
        {
            auto& color = options.lighting.colors[i];
            color = utils::UnpackRgb(section->get(Zones[i] == Zone::Logo ? "LogoColor" : "WheelColor",
                utils::PackRgb(color)), color);
            options.lighting.cycle[i] = section->get(Zones[i] == Zone::Logo ? "CycleLogo" : "CycleWheel", 1) != 0;
        }
    }
    SetOptions(options);
}

void Controller::SaveSettings(std::ostream& out) const
{
    SettingsWriter(out, SettingsSection())
        .Key("StartOnLaunch", m_options.startOnLaunch)
        .Key("EnableMacros", m_options.macrosEnabled)
        .Comment("Effects: 0 Static, 1 Spectrum, 2 Breathing, 3 Reactive, 4 Off")
        .Key("Effect", static_cast<int>(m_options.lighting.effect))
        .Key("Brightness", m_options.lighting.brightness)
        .Key("ReactiveDuration", m_options.lighting.reactiveDuration)
        .Comment("Spectrum cycling can be enabled separately for each light.")
        .Key("CycleLogo", m_options.lighting.cycle[0])
        .Key("CycleWheel", m_options.lighting.cycle[1])
        .Comment("Colors use packed 24-bit RGB in decimal.")
        .Key("LogoColor", utils::PackRgb(m_options.lighting.colors[0]))
        .Key("WheelColor", utils::PackRgb(m_options.lighting.colors[1]))
        .Blank();
}

void Controller::ApplyLighting()
{
#ifdef USE_HIDAPI
    const std::lock_guard lock(m_lightingMutex);
    m_pendingLighting = m_options.lighting;
    m_status = Status::Applying;
    if(!m_lightingWorker.joinable())
        m_lightingWorker = std::jthread([this](std::stop_token stop) { RunLighting(stop); });
    m_lightingChanged.notify_one();
#endif
}

void Controller::RunLighting(std::stop_token stop)
{
#ifdef USE_HIDAPI
    while(!stop.stop_requested())
    {
        Lighting lighting;
        {
            std::unique_lock lock(m_lightingMutex);
            if(!m_lightingChanged.wait(lock, stop, [this] { return m_pendingLighting.has_value(); }) ||
                stop.stop_requested())
                return;
            lighting = *m_pendingLighting;
            m_pendingLighting.reset();
        }
        const auto publishStatus = [this, &lighting](Status status)
        {
            const std::lock_guard lock(m_lightingMutex);
            if(!m_pendingLighting)
                m_status = lighting == m_options.lighting ? status : Status::Ready;
        };

        if(!ClaimDevice())
        {
            publishStatus(Status::InUse);
            continue;
        }

        bool found = false;
        const auto device = OpenMouse(found);
        const auto result = device ? Apply(device.get(), lighting) : (found ? Status::Failed : Status::Missing);
        publishStatus(result);
        if(result != Status::Applied || lighting.effect != Effect::Spectrum ||
            !std::ranges::any_of(lighting.cycle, std::identity{}))
            continue;

        using namespace std::chrono;
        constexpr auto cyclePeriod = 8s;
        constexpr auto frameInterval = 60ms;
        const auto start = steady_clock::now();
        while(!stop.stop_requested())
        {
            {
                std::unique_lock lock(m_lightingMutex);
                if(m_lightingChanged.wait_for(lock, stop, frameInterval, [this] { return m_pendingLighting.has_value(); }) ||
                    stop.stop_requested())
                    break;
            }

            const auto elapsed = duration_cast<milliseconds>(steady_clock::now() - start) % cyclePeriod;
            const auto degrees = static_cast<unsigned>(elapsed * 360 / cyclePeriod);
            if(!UpdateSpectrum(device.get(), lighting, degrees))
            {
                publishStatus(Status::Failed);
                break;
            }
        }
    }
#endif
}

void Controller::UpdateButtonInput(void* window [[maybe_unused]])
{
#ifdef _WIN32
    if(m_options.macrosEnabled == m_inputRequested)
        return;
    if(!m_options.macrosEnabled)
    {
        StopButtonInput();
        return;
    }
    m_inputRequested = true;
    // Both instances would receive the same raw input and run every macro twice.
    if(!ClaimDevice())
        return;
    // Register for button events in the background while leaving normal mouse messages enabled.
    const RAWINPUTDEVICE device{ 1, 2, RIDEV_INPUTSINK, static_cast<HWND>(window) };
    m_inputRegistered = RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
#endif
}

void Controller::StopButtonInput()
{
#ifdef _WIN32
    if(m_inputRegistered)
    {
        const RAWINPUTDEVICE device{ 1, 2, RIDEV_REMOVE, nullptr };
        RegisterRawInputDevices(&device, 1, sizeof(device));
    }
    m_inputRegistered = false;
    m_inputRequested = false;
    m_lastButton.reset();
    const std::lock_guard lock(m_macroMutex);
    m_buttons.clear();
#endif
}

void Controller::HandleButtonInput(void* rawInput [[maybe_unused]])
{
#ifdef _WIN32
    if(!m_inputRegistered || !m_keySink)
        return;
    RAWINPUT input{};
    UINT size = sizeof(input);
    if(GetRawInputData(static_cast<HRAWINPUT>(rawInput), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) ==
        static_cast<UINT>(-1) || input.header.dwType != RIM_TYPEMOUSE || !input.header.hDevice)
        return;
    const auto flags = input.data.mouse.usButtonFlags;
    if(!std::ranges::any_of(Buttons, [flags](const Button& button) { return (flags & button.downFlag) != 0; }))
        return;

    std::array<wchar_t, 512> path{};
    UINT pathSize = static_cast<UINT>(path.size());
    const auto copied = GetRawInputDeviceInfoW(input.header.hDevice, RIDI_DEVICENAME, path.data(), &pathSize);
    if(copied >= path.size() || !IsDeathAdderMousePath(std::wstring_view(path.data(), copied)))
        return;

    const std::lock_guard lock(m_macroMutex);
    for(std::size_t i = 0; i < Buttons.size(); ++i)
    {
        if((flags & Buttons[i].downFlag) != 0)
        {
            m_lastButton = i;
            if(m_buttons.size() < 16)
                m_buttons.push_back(i);
        }
    }
    if(!m_macroWorker.joinable())
        m_macroWorker = std::jthread([this](std::stop_token stop) { RunMacros(stop); });
    m_buttonPressed.notify_one();
#endif
}

void Controller::RunMacros(std::stop_token stop)
{
    while(!stop.stop_requested())
    {
        std::size_t button;
        {
            std::unique_lock lock(m_macroMutex);
            if(!m_buttonPressed.wait(lock, stop, [this] { return !m_buttons.empty(); }) || stop.stop_requested())
                return;
            button = m_buttons.front();
            m_buttons.pop_front();
        }
        try
        {
            m_keySink->OnKeyPressed(Buttons[button].key);
        }
        catch(const std::exception& e)
        {
            LOG(LogLevel::Error, "Razer mouse macro failed: {}", e.what());
        }
    }
}
}
