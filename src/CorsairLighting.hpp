#pragma once

#include "CorsairLightingEffects.hpp"
#include "interface/ISettingsBinding.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace corsair_lighting
{
enum class Status { Unavailable, Disabled, Connecting, Missing, OpenFailed, WriteFailed, Active };

class Controller final : public ISettingsBinding
{
public:
    [[nodiscard]] std::string_view SettingsSection() const override { return "CorsairLighting"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    void SetOptions(Options options);
    void StartConfiguredEffect();
    [[nodiscard]] Options GetOptions() const;
    [[nodiscard]] Frame RenderPreview() const;
    [[nodiscard]] Status GetStatus() const;

private:
    using Clock = std::chrono::steady_clock;
    [[nodiscard]] double PhaseAt(Clock::time_point now) const;
    void Run(std::stop_token stop);

    mutable std::mutex m_mutex;
    std::condition_variable_any m_changed;
    Options m_options;
    Clock::time_point m_phaseTime = Clock::now();
    double m_phase = 0;
    std::atomic<Status> m_status{ Status::Connecting };
    std::jthread m_worker;
};
}
