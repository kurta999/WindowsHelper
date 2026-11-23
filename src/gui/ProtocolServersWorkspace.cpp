#include "pch.hpp"
#include "gui/ProtocolServersWorkspace.hpp"
#include "SettingsReader.hpp"
#include "SettingsWriter.hpp"

#include <nlohmann/json.hpp>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <fstream>
#include <set>
#include <tuple>

namespace protocol_servers
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr size_t MaxFileSize = 16 * 1024 * 1024;
constexpr size_t MaxRegisters = 200000;

fs::path FromUtf8(std::string_view value)
{
    return fs::path(std::u8string(value.begin(), value.end()));
}

std::string ToUtf8(const fs::path& path)
{
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

wxString WxPath(const fs::path& path)
{
    return wxString::FromUTF8(ToUtf8(path));
}

Json Read(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if(size < 0 || size > static_cast<std::streamoff>(MaxFileSize))
        throw std::runtime_error("Cannot open the JSON file or it exceeds 16 MiB.");
    input.seekg(0);
    std::string text(static_cast<std::size_t>(size), '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    if(!input)
        throw std::runtime_error("Cannot read the JSON file.");
    return Json::parse(text);
}

void Write(const fs::path& file, const Json& json)
{
    if(file.has_parent_path())
        fs::create_directories(file.parent_path());
    const auto text = json.dump(2) + '\n';
    if(text.size() > MaxFileSize)
        throw std::runtime_error("The JSON file would exceed 16 MiB.");
    wxTempFile output(WxPath(file));
    if(!output.IsOpened() || !output.Write(text.data(), text.size()) || !output.Commit())
        throw std::runtime_error("Cannot save " + ToUtf8(file) + ".");
}

unsigned Number(const Json& value, unsigned minimum, unsigned maximum, const char* name)
{
    if(value.is_number_unsigned())
    {
        const auto number = value.get<std::uint64_t>();
        if(number >= minimum && number <= maximum)
            return static_cast<unsigned>(number);
    }
    throw std::invalid_argument(std::string("Invalid numeric setting: ") + name);
}

Json SerializeRegisters(const modbus::Slave& map)
{
    Json rows = Json::array();
    for(const auto& entry : map.Registers())
        rows.push_back({entry.unit, static_cast<unsigned>(entry.table), entry.address, entry.value});
    return rows;
}

std::vector<modbus::SlaveRegister> ReadRegisters(const Json& rows)
{
    if(!rows.is_array() || rows.size() > MaxRegisters)
        throw std::invalid_argument("Invalid register array or too many registers.");
    std::vector<modbus::SlaveRegister> result;
    std::set<std::tuple<unsigned, unsigned, unsigned>> addresses;
    result.reserve(rows.size());
    for(const auto& row : rows)
    {
        if(!row.is_array() || row.size() != 4)
            throw std::invalid_argument("A register row requires a unit, table, address and value.");
        const auto unit = Number(row[0], 0, 255, "unit");
        const auto table = Number(row[1], 0, 3, "table");
        const auto address = Number(row[2], 0, 65535, "address");
        const auto value = Number(row[3], 0, table < 2 ? 1 : 65535, "value");
        if(!addresses.emplace(unit, table, address).second)
            throw std::invalid_argument("The register map contains a duplicate address.");
        result.push_back({static_cast<std::uint8_t>(unit), static_cast<modbus::SlaveTable>(table),
            static_cast<std::uint16_t>(address), static_cast<std::uint16_t>(value)});
    }
    return result;
}

void CheckVersion(const Json& json)
{
    if(!json.is_object() || json.value("version", 0) != 1)
        throw std::invalid_argument("Unsupported Protocol Servers JSON file version.");
}

void ReadModbus(const Json& json, modbus::SlaveOptions& options, bool& auto_start)
{
    auto_start = json.at("auto_start").get<bool>();
    options.tcp = json.at("tcp").get<bool>();
    options.address = json.at("address").get<std::string>();
    options.port = static_cast<std::uint16_t>(Number(json.at("port"), 1, 65535, "Modbus port"));
    options.rtu = json.at("rtu").get<bool>();
    options.serial_device = json.at("serial_device").get<std::string>();
    options.baud = Number(json.at("baud"), 1, 4000000, "serial baud rate");
    options.parity = static_cast<modbus::SerialParity>(Number(json.at("parity"), 0, 2, "serial parity"));
    options.stop_bits = Number(json.at("stop_bits"), 1, 2, "serial stop bits");
}

void ReadBroker(const Json& json, mqtt::BrokerOptions& options, bool& auto_start)
{
    auto_start = json.at("auto_start").get<bool>();
    options.address = json.at("address").get<std::string>();
    const auto& listeners = json.at("listeners");
    if(!listeners.is_array() || listeners.size() > 4)
        throw std::invalid_argument("Expected up to four MQTT listeners.");
    options.listeners.clear();
    for(const auto& listener : listeners)
        options.listeners.push_back({static_cast<std::uint16_t>(Number(listener.at("port"), 1, 65535, "MQTT port")),
            listener.at("websockets").get<bool>(), listener.at("tls").get<bool>()});
    options.anonymous = json.at("anonymous").get<bool>();
    options.persistence = json.at("persistence").get<bool>();
    options.executable = FromUtf8(json.at("executable").get<std::string>());
    options.password_file = FromUtf8(json.at("password_file").get<std::string>());
    options.acl_file = FromUtf8(json.at("acl_file").get<std::string>());
    options.certificate = FromUtf8(json.at("certificate").get<std::string>());
    options.private_key = FromUtf8(json.at("private_key").get<std::string>());
    options.max_connections = Number(json.at("max_connections"), 1, 65535, "maximum connections");
    options.max_packet_size = Number(json.at("max_packet_size"), 20, 268435455, "maximum packet size");
    options.max_queued_messages = Number(json.at("max_queued_messages"), 1, 100000, "maximum queued messages");
}
}

void Workspace::LoadSettings(SettingsReader& reader)
{
    const auto section = reader.OptionalSection(SettingsSection());
    m_requestedConfig = section ? FromUtf8(section->get("ConfigFile", std::string{})) : fs::path{};
}

void Workspace::SaveSettings(std::ostream& out) const
{
    SettingsWriter(out, SettingsSection()).Key("ConfigFile", ToUtf8(m_requestedConfig)).Blank();
}

void Workspace::Initialize()
{
    try
    {
        m_config = m_requestedConfig;
        if(m_config.empty())
        {
            const auto folder = m_paths.GetUserLocalDataDir().utf8_string();
            m_config = FromUtf8({folder.data(), folder.size()}) / "protocol-servers.json";
        }
        m_config = fs::absolute(m_config);
        broker_options.data_directory = m_config.parent_path() / (m_config.stem().native() + fs::path("-mqtt").native());
        const wxFileName executable(m_paths.GetExecutablePath());
        const auto folder = executable.GetPath().utf8_string();
#ifdef _WIN32
        m_packagedBroker = FromUtf8({folder.data(), folder.size()}) / "mosquitto" / "mosquitto.exe";
#else
        const auto packaged = FromUtf8({folder.data(), folder.size()}) / "mosquitto" / "mosquitto";
        if(fs::is_regular_file(packaged))
            m_packagedBroker = packaged;
#endif
        if(!fs::exists(m_config))
        {
            const std::array sample{modbus::SlaveRegister{1, modbus::SlaveTable::Coil, 0, 0},
                modbus::SlaveRegister{1, modbus::SlaveTable::DiscreteInput, 0, 0},
                modbus::SlaveRegister{1, modbus::SlaveTable::HoldingRegister, 0, 0},
                modbus::SlaveRegister{1, modbus::SlaveTable::InputRegister, 0, 0}};
            map.Set(sample);
            return;
        }
        const auto json = Read(m_config);
        CheckVersion(json);
        auto serial = modbus_options;
        auto mqtt = broker_options;
        bool modbus_autostart = false;
        bool broker_autostart = false;
        ReadModbus(json.at("modbus"), serial, modbus_autostart);
        ReadBroker(json.at("mqtt"), mqtt, broker_autostart);
        map.Replace(ReadRegisters(json.at("registers")));
        modbus_options = std::move(serial);
        broker_options = std::move(mqtt);
        modbus_auto_start = modbus_autostart;
        broker_auto_start = broker_autostart;
    }
    catch(const std::exception& error)
    {
        config_error = error.what();
    }
}

void Workspace::Start()
{
    if(modbus_auto_start)
        StartModbus();
    if(broker_auto_start)
        StartBroker();
}

void Workspace::Stop()
{
    modbus.Stop();
    broker.Stop();
}

void Workspace::StartModbus()
{
    modbus_error.clear();
    try { modbus.Start(modbus_options); }
    catch(const std::exception& error) { modbus_error = error.what(); }
}

void Workspace::StartBroker()
{
    broker_error.clear();
    try
    {
        auto options = broker_options;
        if(options.executable.empty())
            options.executable = m_packagedBroker;
        broker.Start(std::move(options));
    }
    catch(const std::exception& error) { broker_error = error.what(); }
}

void Workspace::Save() const
{
    Json listeners = Json::array();
    for(const auto& listener : broker_options.listeners)
        listeners.push_back({{"port", listener.port}, {"websockets", listener.websockets}, {"tls", listener.tls}});
    const Json mb{{"auto_start", modbus_auto_start}, {"tcp", modbus_options.tcp}, {"address", modbus_options.address},
        {"port", modbus_options.port}, {"rtu", modbus_options.rtu}, {"serial_device", modbus_options.serial_device},
        {"baud", modbus_options.baud}, {"parity", static_cast<unsigned>(modbus_options.parity)},
        {"stop_bits", modbus_options.stop_bits}};
    const Json mqtt{{"auto_start", broker_auto_start}, {"address", broker_options.address}, {"listeners", listeners},
        {"anonymous", broker_options.anonymous}, {"persistence", broker_options.persistence},
        {"executable", ToUtf8(broker_options.executable)}, {"password_file", ToUtf8(broker_options.password_file)},
        {"acl_file", ToUtf8(broker_options.acl_file)}, {"certificate", ToUtf8(broker_options.certificate)},
        {"private_key", ToUtf8(broker_options.private_key)}, {"max_connections", broker_options.max_connections},
        {"max_packet_size", broker_options.max_packet_size}, {"max_queued_messages", broker_options.max_queued_messages}};
    Write(m_config, {{"version", 1}, {"modbus", mb}, {"mqtt", mqtt}, {"registers", SerializeRegisters(map)}});
}

void Workspace::ImportRegisters(const fs::path& file)
{
    const auto json = Read(file);
    CheckVersion(json);
    map.Replace(ReadRegisters(json.at("registers")));
}

void Workspace::ExportRegisters(const fs::path& file) const
{
    Write(file, {{"version", 1}, {"registers", SerializeRegisters(map)}});
}
}
