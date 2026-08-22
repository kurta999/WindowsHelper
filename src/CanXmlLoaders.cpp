#include "pch_core.hpp"
#include "CanXmlLoaders.hpp"
#include "utils/XmlDocument.hpp"
#include "utils/TextStyleXml.hpp"
#include "Logger.hpp"
#include "Utils.hpp"

#include <bitfield/bitfield.h>

bool XmlCanEntryLoader::Load(const std::filesystem::path& path, std::vector<std::unique_ptr<CanTxEntry>>& e)
{
    auto document = utils::xml::Load(path);
    if(!document)
        return false;

    boost::property_tree::ptree& pt = *document;
    try
    {
        for(const boost::property_tree::ptree::value_type& v : pt.get_child("CanUsbXml"))
        {
            std::string frame_id_str = v.second.get_child("ID").get_value<std::string>();
            /* These three loaders each wrapped std::stoi in the same try/catch.
               std::stoi also stopped at the first bad character, so a FrameID
               of "12G" loaded as 0x12 rather than being reported. */
            const std::optional<uint32_t> parsed_id = utils::TryParse<uint32_t>(
                frame_id_str, utils::ParseMode::Whole, 16);
            if(!parsed_id)
            {
                LOG(LogLevel::Error, "Invalid FrameID format, expected hexadecimal (FrameID: {})", frame_id_str);
                continue;
            }
            const uint32_t frame_id = *parsed_id;

            if(std::ranges::count(e, frame_id, &CanTxEntry::id) != 0)
            {
                LOG(LogLevel::Warning, "CAN frame with FrameID {} already in TX List, skipping", frame_id_str);
                continue;
            }

            char bytes[128] = { 0 };
            std::string hex_str = v.second.get_child("Data").get_value<std::string>();
            boost::algorithm::erase_all(hex_str, " ");
            if(hex_str.length() > 16)
                hex_str.erase(16, hex_str.length() - 16);

            if(!utils::ConvertHexStringToBuffer(hex_str, std::span{ bytes }))
            {
                LOG(LogLevel::Warning, "CAN frame {} has invalid hex Data '{}', skipping", frame_id_str, hex_str);
                continue;
            }

            const utils::xml::OptionalTextStyle style = utils::xml::ReadOptionalTextStyle(v);

            size_t data_len = hex_str.length() / 2;
            e.push_back(std::make_unique<CanTxEntry>(frame_id, reinterpret_cast<uint8_t*>(bytes), static_cast<uint8_t>(data_len),
                v.second.get_child("Period").get_value<int>(),
                v.second.get_child("LogLevel").get_value<uint8_t>(),
                v.second.get_child("Favourite").get_value<uint8_t>(),
                v.second.get_child("Comment").get_value<std::string>(),
                style.color, style.bg_color, style.is_bold, style.scale, style.font_face));
        }
    }
    catch(const std::exception& e)
    {
        /* utils::xml::Load already reported anything that was not well-formed,
           so what reaches here is a document that parsed but does not contain
           what this loader expects - a missing element or an unreadable value. */
        LOG(LogLevel::Error, "Malformed {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}

bool XmlCanEntryLoader::Save(const std::filesystem::path& path, std::vector<std::unique_ptr<CanTxEntry>>& e) const
{
    boost::property_tree::ptree pt;
    auto& root_node = pt.add_child("CanUsbXml", boost::property_tree::ptree{});
    for(auto& i : e)
    {
        std::string hex;
        utils::ConvertHexBufferToString(i->data, hex);

        auto& frame_node = root_node.add_child("Frame", boost::property_tree::ptree{});
        frame_node.add("ID",        std::format("{:X}", i->id));
        frame_node.add("Data",      hex);
        frame_node.add("Period",    i->period);
        frame_node.add("LogLevel",  i->log_level);
        frame_node.add("Favourite", i->favourite_level);
        frame_node.add("Comment",   i->comment);

        utils::xml::WriteOptionalTextStyle(frame_node, i->m_color, i->m_bg_color,
            i->m_is_bold, i->m_scale, i->m_font_face);
    }

    return utils::xml::Save(path, pt);
}

bool XmlCanRxEntryLoader::Load(const std::filesystem::path& path, std::unordered_map<uint32_t, std::string>& e, std::unordered_map<uint32_t, uint8_t>& loglevels)
{
    auto document = utils::xml::Load(path);
    if(!document)
        return false;

    boost::property_tree::ptree& pt = *document;
    try
    {
        for(const boost::property_tree::ptree::value_type& v : pt.get_child("CanUsbRxXml"))
        {
            std::string frame_id_str = v.second.get_child("ID").get_value<std::string>();
            /* These three loaders each wrapped std::stoi in the same try/catch.
               std::stoi also stopped at the first bad character, so a FrameID
               of "12G" loaded as 0x12 rather than being reported. */
            const std::optional<uint32_t> parsed_id = utils::TryParse<uint32_t>(
                frame_id_str, utils::ParseMode::Whole, 16);
            if(!parsed_id)
            {
                LOG(LogLevel::Error, "Invalid FrameID format, expected hexadecimal (FrameID: {})", frame_id_str);
                continue;
            }
            const uint32_t frame_id = *parsed_id;

            if(std::ranges::count(e, frame_id, [](const auto& item) { return item.first; }) != 0)
            {
                LOG(LogLevel::Warning, "CAN frame with FrameID {} already in RX List, skipping", frame_id_str);
                continue;
            }

            e[frame_id]         = v.second.get_child("Comment").get_value<std::string>();
            loglevels[frame_id] = v.second.get_child("LogLevel").get_value<uint8_t>();
        }
    }
    catch(const std::exception& e)
    {
        /* utils::xml::Load already reported anything that was not well-formed,
           so what reaches here is a document that parsed but does not contain
           what this loader expects - a missing element or an unreadable value. */
        LOG(LogLevel::Error, "Malformed {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}

bool XmlCanRxEntryLoader::Save(const std::filesystem::path& path, std::unordered_map<uint32_t, std::string>& e, std::unordered_map<uint32_t, uint8_t>& loglevels) const
{
    boost::property_tree::ptree pt;
    auto& root_node = pt.add_child("CanUsbRxXml", boost::property_tree::ptree{});
    for(auto& [id, comment] : e)
    {
        auto& frame_node = root_node.add_child("Frame", boost::property_tree::ptree{});
        frame_node.add("ID",       std::format("{:X}", id));
        frame_node.add("Comment",  comment);
        frame_node.add("LogLevel", loglevels[id]);
    }

    return utils::xml::Save(path, pt);
}

bool XmlCanMappingLoader::Load(const std::filesystem::path& path, CanMapping& mapping, CanFrameMetadataMap& metadata)
{
    auto document = utils::xml::Load(path);
    if(!document)
        return false;

    boost::property_tree::ptree& pt = *document;
    try
    {
        for(const boost::property_tree::ptree::value_type& v : pt.get_child("CanFrameMapping"))
        {
            std::string frame_id_str = v.second.get_child("ID").get_value<std::string>();
            std::string frame_name   = v.second.get_child("Name").get_value<std::string>();
            /* These three loaders each wrapped std::stoi in the same try/catch.
               std::stoi also stopped at the first bad character, so a FrameID
               of "12G" loaded as 0x12 rather than being reported. */
            const std::optional<uint32_t> parsed_id = utils::TryParse<uint32_t>(
                frame_id_str, utils::ParseMode::Whole, 16);
            if(!parsed_id)
            {
                LOG(LogLevel::Error, "Invalid FrameID format, expected hexadecimal (FrameID: {})", frame_id_str);
                continue;
            }
            const uint32_t frame_id = *parsed_id;

            if(frame_name.empty())
                LOG(LogLevel::Warning, "Empty frame name for FrameID: {:X}", frame_id);

            auto& meta      = metadata[frame_id];
            meta.name       = std::move(frame_name);
            meta.size       = v.second.get_child("Size").get_value<uint8_t>();
            meta.direction  = v.second.get_child("Direction").get_value<char>();

            uint8_t calculated_size = 0;
            for(const boost::property_tree::ptree::value_type& m : v.second)
            {
                if(m.first != "Mapping")
                    continue;

                uint8_t     offset = m.second.get<uint8_t>("<xmlattr>.offset");
                uint8_t     len    = m.second.get<uint8_t>("<xmlattr>.len");
                std::string type   = m.second.get<std::string>("<xmlattr>.type");
                std::string name   = m.second.get_value<std::string>();

                CanBitfieldType bitfield_type = GetTypeFromString(type);
                if(bitfield_type == CBT_INVALID)
                {
                    LOG(LogLevel::Warning, "Invalid type for frame mapping. FrameID: {:X}, type: {}", frame_id, type);
                    continue;
                }

                if(mapping.contains(frame_id) &&
                   std::ranges::count(mapping[frame_id], offset, [](const auto& item) { return item.first; }) != 0)
                {
                    LOG(LogLevel::Warning, "Duplicate offset for FrameID: {}, Name: {}, Offset: {} - skipping", frame_id_str, name, offset);
                    continue;
                }

                auto [type_min, type_max] = GetMinMaxForType(bitfield_type);

                int64_t min_val = type_min;
                int64_t max_val = type_max;
                uint32_t color    = DEFAULT_TXTCTRL_FOREGROUND;
                uint32_t bg_color = DEFAULT_TXTCTRL_BACKGROUND;
                bool     is_bold  = false;
                float    scale    = 1.0f;

                if(auto v_ = m.second.get_optional<int64_t>("<xmlattr>.min"))
                    min_val = std::max(*v_, type_min);
                if(auto v_ = m.second.get_optional<int64_t>("<xmlattr>.max"))
                    max_val = std::min(*v_, type_max);
                if(auto v_ = m.second.get_optional<std::string>("<xmlattr>.color"))
                    color = utils::ColorStringToInt(*v_);
                if(auto v_ = m.second.get_optional<std::string>("<xmlattr>.bg_color"))
                    bg_color = utils::ColorStringToInt(*v_);
                if(auto v_ = m.second.get_optional<bool>("<xmlattr>.bold"))
                    is_bold = *v_;
                if(auto v_ = m.second.get_optional<float>("<xmlattr>.scale"))
                    scale = *v_;

                std::string description;
                if(auto v_ = m.second.get_optional<std::string>("<xmlattr>.desc"))
                {
                    description = *v_;
                    boost::algorithm::replace_all(description, "\\n", "\n");
                }

                mapping[frame_id].try_emplace(offset, std::make_unique<CanMap>(
                    std::move(name), bitfield_type, len, min_val, max_val,
                    std::move(description), color, bg_color, is_bold, scale));
                calculated_size += len;
            }

            if((calculated_size / 8) > meta.size)
                LOG(LogLevel::Warning, "Calculated size for frame {} ({}) is bigger than predefined {}!", meta.name, calculated_size, meta.size);
        }
    }
    catch(const std::exception& e)
    {
        /* utils::xml::Load already reported anything that was not well-formed,
           so what reaches here is a document that parsed but does not contain
           what this loader expects - a missing element or an unreadable value. */
        LOG(LogLevel::Error, "Malformed {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}

bool XmlCanMappingLoader::Save(const std::filesystem::path& path, CanMapping& mapping, const CanFrameMetadataMap& metadata) const
{
    boost::property_tree::ptree pt;
    auto& root_node = pt.add_child("CanFrameMapping", boost::property_tree::ptree{});
    for(auto& [frame_id, fields] : mapping)
    {
        auto& frame_node = root_node.add_child("Frame", boost::property_tree::ptree{});
        frame_node.add("ID", std::format("{:X}", frame_id));

        const CanFrameMetadata* meta = nullptr;
        if(auto it = metadata.find(frame_id); it != metadata.end())
            meta = &it->second;

        frame_node.add("Name",      meta ? meta->name      : "");
        frame_node.add("Size",      meta ? meta->size      : uint8_t{0});
        frame_node.add("Direction", std::format("{:c}", meta ? meta->direction : 'T'));

        for(auto& [offset, m] : fields)
        {
            auto& child = frame_node.add("Mapping", m->m_Name);
            child.put("<xmlattr>.offset", offset);
            child.put("<xmlattr>.len",    m->m_Size);
            child.put("<xmlattr>.type",   GetStringFromType(m->m_Type));
            child.put("<xmlattr>.min",    m->m_MinVal);
            child.put("<xmlattr>.max",    m->m_MaxVal);

            if(m->m_color != DEFAULT_TXTCTRL_FOREGROUND)
                child.put("<xmlattr>.color",    utils::ColorIntToString(m->m_color));
            if(m->m_bg_color != DEFAULT_TXTCTRL_BACKGROUND)
                child.put("<xmlattr>.bg_color", utils::ColorIntToString(m->m_bg_color));
            if(m->m_is_bold)
                child.put("<xmlattr>.bold", true);
            if(m->m_scale != 1.0f)
                child.put("<xmlattr>.scale", m->m_scale);

            if(!m->m_Description.empty())
            {
                std::string desc = m->m_Description;
                boost::algorithm::replace_all(desc, "\n", "\\n");
                child.put("<xmlattr>.desc", desc);
            }
        }
    }

    return utils::xml::Save(path, pt);
}

CanBitfieldType XmlCanMappingLoader::GetTypeFromString(std::string_view input)
{
    auto ret = std::ranges::find_if(m_CanBitfieldTypeMap, [input](const auto& item) { return item.second == input; });
    return ret != m_CanBitfieldTypeMap.cend() ? ret->first : CBT_INVALID;
}

std::string_view XmlCanMappingLoader::GetStringFromType(CanBitfieldType type)
{
    auto it = m_CanBitfieldTypeMap.find(type);
    return it != m_CanBitfieldTypeMap.end() ? it->second : m_CanBitfieldTypeMap[CBT_INVALID];
}

std::pair<int64_t, int64_t> XmlCanMappingLoader::GetMinMaxForType(CanBitfieldType type)
{
    auto it = m_CanTypeSizes.find(type);
    return it != m_CanTypeSizes.end() ? it->second : m_CanTypeSizes[CBT_INVALID];
}
