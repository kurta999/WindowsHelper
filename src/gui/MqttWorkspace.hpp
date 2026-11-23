#pragma once

#include "MqttClient.hpp"
#include "interface/ISettingsBinding.hpp"

#include <wx/string.h>

#include <map>
#include <optional>

namespace mqtt
{
struct Record
{
    std::string profileId;
    std::string profileName;
    Event event;
};

class Workspace final : public ISettingsBinding
{
public:
    std::string_view SettingsSection() const override { return "MqttClient"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    void Initialize();
    void Start();
    void Stop();
    [[nodiscard]] std::vector<Record> Poll();

    [[nodiscard]] const std::vector<Profile>& Profiles() const { return m_profiles; }
    [[nodiscard]] const Profile* Find(const std::string& id) const;
    [[nodiscard]] State Status(const std::string& id) const;
    [[nodiscard]] Counters Statistics(const std::string& id) const;
    [[nodiscard]] State Status() const;
    [[nodiscard]] const std::string& LoadError() const { return m_error; }

    [[nodiscard]] Secrets Credentials(const std::string& id) const;
    void SaveProfile(Profile profile, std::optional<Secrets> credentials = std::nullopt);
    void Remove(const std::string& id);
    void Import(const wxString& path);
    void Export(const wxString& path) const;

    void Connect(const std::string& id);
    void Disconnect(const std::string& id);
    void Test(const std::string& id);
    [[nodiscard]] std::string Send(const std::string& id, Publish publish);
    [[nodiscard]] bool Subscribed(const std::string& id, const std::string& filter) const;

private:
    Client& Ensure(const Profile& profile);
    void Save(const std::vector<Profile>& profiles) const;
    void Report(const Profile& profile, std::string message);

    std::string m_configPath = "mqtt-profiles.json";
    wxString m_path;
    std::string m_error;
    std::vector<Profile> m_profiles;
    std::map<std::string, Secrets> m_credentials;
    std::map<std::string, std::unique_ptr<Client>> m_clients;
    std::map<std::string, std::unique_ptr<Client>> m_tests;
    std::vector<Record> m_notices;
    bool m_dirty = false;
    std::chrono::steady_clock::time_point m_saveAt;
};
}
