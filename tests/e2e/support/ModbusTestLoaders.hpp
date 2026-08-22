#pragma once

// In-memory configuration source for the ModbusEntryHandler tests.
//
// The production loader parses XML or JSON off disk; XmlConfigurationTests and
// ModbusJsonDeviceFileTests already cover that. What the handler tests care
// about is what the handler does with a configuration once it has one, so they
// hand it a seeded register model instead of a file.
//
// The loader also carries the multi-device concept HybridModbusEntryLoader
// exposes, because ModbusEntryHandler::ChangeDevice is defined entirely in
// terms of it.

#include "IModbusEntry.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace e2e
{
// !\brief One bitfield inside a register, as <Mapping> would declare it.
struct ModbusMappingSeed
{
    std::uint8_t offset{};
    std::uint8_t size{};
    ModbusBitfieldType type{ MBT_UI8 };
    std::string name;
};

// !\brief One register or coil in the configuration.
struct ModbusItemSeed
{
    std::string name;
    std::size_t offset{};
    ModbusBitfieldType type{ MBT_UI16 };
    ModbusRegisterByteOrder byte_order{ ModbusRegisterByteOrder::Default };
    std::optional<std::size_t> register_size;
    int manual_address = -1;
    std::uint32_t branches = 0xFFFFFFFFu;
    std::vector<ModbusMappingSeed> mapping;
};

// !\brief Everything Load() hands back for one device.
struct ModbusDeviceSeed
{
    std::uint8_t slave_id = 1;
    std::vector<ModbusItemSeed> coils;
    std::vector<ModbusItemSeed> input_status;
    std::vector<ModbusItemSeed> holding;
    std::vector<ModbusItemSeed> input;
    NumModbusEntries entries;
};

class InMemoryModbusEntryLoader final : public IModbusEntryLoader, public IModbusDeviceCatalog
{
public:
    explicit InMemoryModbusEntryLoader(std::string default_device = "device-a") :
        m_selected(std::move(default_device))
    {
        devices[m_selected] = {};
    }

    // !\brief The device Load() will describe, and the one SelectDevice() switches between.
    std::map<std::string, ModbusDeviceSeed> devices;

    // !\brief Makes the next SelectDevice() call fail, as an unknown device name would.
    bool reject_next_select = false;

    // !\brief Makes the next Load() call fail, as an unreadable file would.
    bool fail_next_load = false;

    /* --- Observation --- */
    int load_count = 0;
    mutable int save_count = 0;
    mutable std::filesystem::path last_saved_path;
    mutable std::size_t last_saved_holding_count = 0;

    // A seeded device always states its slave address, so the fallback the
    // interface offers for a file that does not name one is unused here.
    [[nodiscard]] std::optional<ModbusDeviceLayout> Load(const std::filesystem::path&, std::uint32_t,
        std::uint8_t) override
    {
        ++load_count;
        if(fail_next_load)
        {
            fail_next_load = false;
            return std::nullopt;
        }

        const auto device = devices.find(m_selected);
        if(device == devices.end())
            return std::nullopt;

        ModbusDeviceLayout layout;
        layout.slaveId = device->second.slave_id;
        Build(device->second.coils, layout.coils);
        Build(device->second.input_status, layout.inputStatus);
        Build(device->second.holding, layout.holding);
        Build(device->second.input, layout.input);

        layout.counts = device->second.entries;
        if(layout.counts.coils == 0xFFFF) layout.counts.coils = layout.coils.size();
        if(layout.counts.inputStatus == 0xFFFF) layout.counts.inputStatus = layout.inputStatus.size();
        if(layout.counts.holdingRegisters == 0xFFFF) layout.counts.holdingRegisters = layout.holding.size();
        if(layout.counts.inputRegisters == 0xFFFF) layout.counts.inputRegisters = layout.input.size();
        return layout;
    }

    bool Save(const std::filesystem::path& path, const ModbusDeviceLayout& layout) const override
    {
        ++save_count;
        last_saved_path = path;
        last_saved_holding_count = layout.holding.size();
        return true;
    }

    IModbusDeviceCatalog* DeviceCatalog() override { return this; }

    std::vector<std::string> GetAvailableDevices(const std::filesystem::path&) const override
    {
        std::vector<std::string> names;
        names.reserve(devices.size());
        for(const auto& [name, unused] : devices)
            names.push_back(name);
        return names;
    }

    bool SelectDevice(const std::string& device) override
    {
        if(reject_next_select)
        {
            reject_next_select = false;
            return false;
        }
        if(!devices.contains(device))
            return false;
        m_selected = device;
        return true;
    }

    std::string GetSelectedDevice() const override { return m_selected; }

private:
    static void Build(const std::vector<ModbusItemSeed>& seeds, ModbusItemType& out)
    {
        out.clear();
        for(const auto& seed : seeds)
        {
            ModbusMapping mapping;
            for(const auto& field : seed.mapping)
            {
                mapping.try_emplace(field.offset, std::make_unique<ModbusMap>(field.name, field.type,
                    field.size, 0u, 0u, std::string{}, 0u, 0u, false, 1.0f));
            }

            auto item = std::make_unique<ModbusItem>(seed.name, std::uint8_t{ 0 }, seed.offset,
                seed.type, ModbusValueFormat::MVF_DEC, std::string{}, mapping, 0, 0, 0);
            item->m_NetworkByteOrder = seed.byte_order;
            item->m_RegisterSize = seed.register_size;
            item->m_ManualAddress = seed.manual_address;
            item->branches = seed.branches;
            out.push_back(std::move(item));
        }
    }

    std::string m_selected;
};

// !\brief Records the recording-saved callback the application uses to raise a toast.
class RecordingModbusEventSink final : public IModbusEventSink
{
public:
    void OnModbusRecordingSaved(const std::filesystem::path& path, std::int64_t duration_ns) override
    {
        std::scoped_lock lock(m_mutex);
        ++saved_count;
        last_path = path;
        last_duration_ns = duration_ns;
    }

    [[nodiscard]] int SavedCount() const
    {
        std::scoped_lock lock(m_mutex);
        return saved_count;
    }

    [[nodiscard]] std::filesystem::path LastPath() const
    {
        std::scoped_lock lock(m_mutex);
        return last_path;
    }

    [[nodiscard]] std::int64_t LastDurationNs() const
    {
        std::scoped_lock lock(m_mutex);
        return last_duration_ns;
    }

private:
    mutable std::mutex m_mutex;
    int saved_count = 0;
    std::filesystem::path last_path;
    std::int64_t last_duration_ns = 0;
};

// !\brief Stands in for ModbusMasterPanel, recording which rows the handler flagged as changed.
class RecordingModbusHelper final : public IModbusValueObserver
{
public:
    void AppendLog(std::chrono::steady_clock::time_point&, std::uint8_t, std::uint8_t, std::uint8_t,
        const std::vector<std::uint8_t>&)
    {
    }

    void OnMaxEntriesReached()
    {
        std::scoped_lock lock(m_mutex);
        ++max_entries_reached;
    }

    void RefreshItems() override
    {
        std::scoped_lock lock(m_mutex);
        ++refresh_count;
    }

    void QueueValueChanges(IModbusValueObserver::Table table, const std::vector<std::uint8_t>& rows) override
    {
        std::scoped_lock lock(m_mutex);
        for(const auto row : rows)
            changed[table].insert(row);
        ++queue_count;
    }

    [[nodiscard]] std::set<std::uint8_t> ChangedRows(IModbusValueObserver::Table table) const
    {
        std::scoped_lock lock(m_mutex);
        const auto found = changed.find(table);
        return found == changed.end() ? std::set<std::uint8_t>{} : found->second;
    }

    [[nodiscard]] int RefreshCount() const
    {
        std::scoped_lock lock(m_mutex);
        return refresh_count;
    }

    [[nodiscard]] int MaxEntriesReached() const
    {
        std::scoped_lock lock(m_mutex);
        return max_entries_reached;
    }

    void Clear()
    {
        std::scoped_lock lock(m_mutex);
        changed.clear();
        queue_count = 0;
    }

private:
    mutable std::mutex m_mutex;
    std::map<IModbusValueObserver::Table, std::set<std::uint8_t>> changed;
    int queue_count = 0;
    int refresh_count = 0;
    int max_entries_reached = 0;
};
}
