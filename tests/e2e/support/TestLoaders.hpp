#pragma once

// In-memory loaders for the composition roots the end-to-end tests build.
//
// The production loaders read XML from disk. The transport tests care about
// bytes on the wire, not about file parsing, so they hand the handlers a seeded
// in-memory configuration instead. The DID tests that do exercise the XML
// loaders use the production XmlDidLoader directly.

#include "CanModels.hpp"
#include "DidHandler.hpp"
#include "interface/ICanEntry.hpp"
#include "interface/IDidLoader.hpp"

#include <memory>
#include <vector>

namespace e2e
{
class InMemoryCanEntryLoader final : public ICanEntryLoader
{
public:
    struct Seed
    {
        uint32_t id{};
        std::vector<uint8_t> data;
        uint32_t period{};
        std::string comment;
    };

    // !\brief Adds a periodic transmit entry. A period of zero means "on demand only".
    void Add(uint32_t id, std::vector<uint8_t> data, uint32_t period = 0, const std::string& comment = {})
    {
        seeds.push_back(Seed{ id, std::move(data), period, comment });
    }

    bool Load(const std::filesystem::path&, std::vector<std::unique_ptr<CanTxEntry>>& entries) override
    {
        entries.clear();
        for(auto& seed : seeds)
        {
            entries.push_back(std::make_unique<CanTxEntry>(seed.id, seed.data.data(),
                static_cast<uint8_t>(seed.data.size()), seed.period, uint8_t{ 1 }, uint8_t{ 1 },
                seed.comment, std::nullopt, std::nullopt, std::nullopt));
        }
        return true;
    }

    bool Save(const std::filesystem::path&, std::vector<std::unique_ptr<CanTxEntry>>&) const override
    {
        return true;
    }

    std::vector<Seed> seeds;
};

class InMemoryCanRxEntryLoader final : public ICanRxEntryLoader
{
public:
    bool Load(const std::filesystem::path&, std::unordered_map<uint32_t, std::string>& comments,
        std::unordered_map<uint32_t, uint8_t>& log_levels) override
    {
        comments = seed_comments;
        log_levels = seed_log_levels;
        return true;
    }

    bool Save(const std::filesystem::path&, std::unordered_map<uint32_t, std::string>&,
        std::unordered_map<uint32_t, uint8_t>&) const override
    {
        return true;
    }

    std::unordered_map<uint32_t, std::string> seed_comments;
    std::unordered_map<uint32_t, uint8_t> seed_log_levels;
};

class InMemoryCanMappingLoader final : public ICanMappingLoader
{
public:
    // !\brief One bitfield inside a frame, as <Mapping> would declare it.
    struct FieldSeed
    {
        std::uint8_t offset{};
        std::uint8_t size{};
        CanBitfieldType type{ CBT_UI8 };
        std::string name;
    };

    // !\brief Describes a frame: its name and size in the metadata, its fields in the mapping.
    void AddFrame(std::uint32_t frame_id, const std::string& name, std::uint8_t size,
        std::vector<FieldSeed> fields, char direction = 'T')
    {
        seed_metadata[frame_id] = CanFrameMetadata{ name, size, direction };
        seed_fields[frame_id] = std::move(fields);
    }

    bool Load(const std::filesystem::path&, CanMapping& mapping, CanFrameMetadataMap& metadata) override
    {
        metadata = seed_metadata;
        mapping.clear();
        for(const auto& [frame_id, fields] : seed_fields)
        {
            for(const auto& field : fields)
            {
                mapping[frame_id].try_emplace(field.offset, std::make_unique<CanMap>(field.name,
                    field.type, field.size, 0, 0, std::string{}, 0u, 0u, false, 1.0f));
            }
        }
        return true;
    }

    bool Save(const std::filesystem::path&, CanMapping&, const CanFrameMetadataMap&) const override
    {
        return true;
    }

    CanFrameMetadataMap seed_metadata;
    std::map<std::uint32_t, std::vector<FieldSeed>> seed_fields;
};

class InMemoryDidLoader final : public IDidLoader
{
public:
    // !\brief Adds a DID definition the handler will offer for reading.
    void Add(uint16_t did, DidEntryType type, const std::string& name, size_t length)
    {
        seeds.push_back(Seed{ did, type, name, length });
    }

    bool Load(const std::filesystem::path&, DidMap& map) override
    {
        for(const auto& seed : seeds)
            map[seed.did] = std::make_unique<DidEntry>(seed.did, seed.type, seed.name, "", "", seed.length);
        ++load_count;
        return true;
    }

    bool Save(const std::filesystem::path&, const DidMap& map) const override
    {
        saved.clear();
        for(const auto& [did, entry] : map)
            saved[did] = entry->value_str;
        ++save_count;
        return true;
    }

    struct Seed
    {
        uint16_t did{};
        DidEntryType type{};
        std::string name;
        size_t length{};
    };

    std::vector<Seed> seeds;
    mutable std::map<uint16_t, std::string> saved;
    mutable int save_count = 0;
    int load_count = 0;
};
}
