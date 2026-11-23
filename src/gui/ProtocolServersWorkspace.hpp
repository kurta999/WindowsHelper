#pragma once

#include "ModbusSlave.hpp"
#include "ModbusSlaveService.hpp"
#include "MqttBroker.hpp"
#include "interface/ISettingsBinding.hpp"

#include <filesystem>

class wxStandardPaths;

namespace protocol_servers
{
class Workspace final : public ISettingsBinding
{
public:
    explicit Workspace(const wxStandardPaths& paths) : m_paths(paths) {}
    std::string_view SettingsSection() const override { return "ProtocolServers"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out) const override;

    void Initialize();
    void Start();
    void Stop();
    void StartModbus();
    void StartBroker();
    void Save() const;
    void ImportRegisters(const std::filesystem::path& file);
    void ExportRegisters(const std::filesystem::path& file) const;

    modbus::Slave map;
    modbus::SlaveService modbus{map};
    mqtt::Broker broker;
    modbus::SlaveOptions modbus_options;
    mqtt::BrokerOptions broker_options;
    bool modbus_auto_start = false;
    bool broker_auto_start = false;
    std::string modbus_error;
    std::string broker_error;
    std::string config_error;

private:
    const wxStandardPaths& m_paths;
    std::filesystem::path m_requestedConfig;
    std::filesystem::path m_config;
    std::filesystem::path m_packagedBroker;
};
}
