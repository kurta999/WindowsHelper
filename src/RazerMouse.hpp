#pragma once

#include "RazerMouseProtocol.hpp"
#include "interface/ISettingsBinding.hpp"
#include "platform/InstanceDeviceLock.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

class IKeySink;

namespace razer_mouse
{
struct Lighting
{
    Effect effect = Effect::Static;
    int brightness = 70;
    int reactiveDuration = 2;
    static constexpr std::array<utils::Rgb, Zones.size()> DefaultColors{{ { 0, 255, 80 }, { 0, 160, 255 } }};

    std::array<utils::Rgb, Zones.size()> colors = DefaultColors;
    std::array<bool, Zones.size()> cycle{ true, true };

    [[nodiscard]] constexpr bool Cycles(std::size_t zone) const
    {
        return effect == Effect::Spectrum && cycle[zone];
    }

    [[nodiscard]] constexpr utils::Rgb ColorAt(std::size_t zone, unsigned degrees = 0) const
    {
        const auto color = colors[zone];
        if(!Cycles(zone))
            return color;
        // A neutral color has no hue, so start from this zone's default.
        const bool neutral = color.r == color.g && color.g == color.b;
        return RotateHue(neutral ? DefaultColors[zone] : color, degrees);
    }

    bool operator==(const Lighting&) const = default;
};

struct Options
{
    Lighting lighting;
    bool startOnLaunch = false;
    bool macrosEnabled = false;
    bool operator==(const Options&) const = default;
};

enum class Status { Unavailable, Ready, Applying, Applied, Missing, Failed, InUse };

class Controller final : public ISettingsBinding
{
public:
    Controller();
    [[nodiscard]] std::string_view SettingsSection() const override { return "RazerMouse"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    // Options and the raw-input registration belong to the GUI thread.
    [[nodiscard]] Options GetOptions() const { return m_options; }
    void SetOptions(Options options);
    void ApplyLighting();
    [[nodiscard]] Status GetStatus() const { return m_status.load(); }

    void SetKeySink(IKeySink& sink) { m_keySink = &sink; }
    void UpdateButtonInput(void* window);
    void StopButtonInput();
    void HandleButtonInput(void* rawInput);
    [[nodiscard]] bool IsButtonInputRegistered() const { return m_inputRegistered; }
    [[nodiscard]] std::optional<std::size_t> LastButton() const { return m_lastButton; }

private:
    void RunLighting(std::stop_token stop);
    void RunMacros(std::stop_token stop);
    // !\brief Claim the mouse for this instance on first use; logs once when another instance holds it
    bool ClaimDevice();

    // Held from the first lighting or macro use until the controller is destroyed.
    platform::InstanceDeviceLock m_instanceLock{ L"Local\\WindowsHelper.RazerMouse" };
    std::atomic_bool m_inUseReported{ false };

    Options m_options;
    IKeySink* m_keySink = nullptr;
    bool m_inputRegistered = false;
#ifdef _WIN32
    bool m_inputRequested = false;
#endif
    std::optional<std::size_t> m_lastButton;
    std::atomic<Status> m_status{ Status::Unavailable };

    std::mutex m_lightingMutex;
    std::condition_variable_any m_lightingChanged;
    std::optional<Lighting> m_pendingLighting;
    std::jthread m_lightingWorker;

    std::mutex m_macroMutex;
    std::condition_variable_any m_buttonPressed;
    std::deque<std::size_t> m_buttons;
    std::jthread m_macroWorker;
};
}
