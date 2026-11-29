#include "ModbusValueIo.hpp"
#include "utils/NumberParsing.hpp"

#include <cmath>
#include <format>
#include <spanstream>
#include <type_traits>

namespace modbus_values
{
namespace
{
// !\brief The section headings, in the order Format writes them.
constexpr std::string_view kCoilsHeading = "Coils";
constexpr std::string_view kInputStatusHeading = "Input Status";
constexpr std::string_view kHoldingHeading = "Holding Registers";
constexpr std::string_view kInputHeading = "Input Registers";

enum class Section
{
    None,
    Coils,
    InputStatus,
    HoldingRegisters,
    InputRegisters
};

/* The held alternative formats itself. The ternary this replaced made both arms
   float, so a 64-bit integer register was exported through a float and lost its
   low digits. */
[[nodiscard]] std::string ValueText(const ModbusItem& item)
{
    return item.m_Value.Visit([](auto value) { return std::format("{}", value); });
}

void AppendBoolTable(std::string& out, std::string_view heading, const ModbusItemType& items)
{
    out += heading;
    out += '\n';
    for(const auto& item : items)
        out += std::format("{}: {}\n", item->m_Name, item->m_Value.Integer() != 0);
}

void AppendValueTable(std::string& out, std::string_view heading, const ModbusItemType& items)
{
    out += heading;
    out += '\n';
    for(const auto& item : items)
        out += std::format("{}: {}\n", item->m_Name, ValueText(*item));
}

std::optional<bool> ParseBool(std::string_view text)
{
    if(text == "true" || text == "1")
        return true;
    if(text == "false" || text == "0")
        return false;
    return std::nullopt;
}

void ApplyHoldingValue(ModbusItem& item, std::size_t index, std::string_view text,
    std::vector<ModbusWrite>& writes)
{
    if(item.m_Type == MBT_BOOL)
    {
        if(const auto value = ParseBool(text); value && item.m_Value.SetInteger(*value))
            writes.push_back(ModbusHoldingWrite{ index, *value });
        return;
    }

    DispatchModbusBitfieldType(item.m_Type, [&]<typename T>
    {
        const auto value = utils::TryParse<T>(text);
        if constexpr(std::is_floating_point_v<T>)
        {
            if(!value || !std::isfinite(*value))
                return;
            if constexpr(std::is_same_v<T, float>)
            {
                if(item.m_Value.SetFloat(*value))
                    writes.push_back(ModbusFloatWrite{ index, *value });
            }
            else if(item.m_Value.SetDouble(*value))
                writes.push_back(ModbusDoubleWrite{ index, *value });
        }
        else
        {
            using Unsigned = std::make_unsigned_t<T>;
            // Existing dumps represent signed registers with their unsigned wire bits.
            const auto raw = value ? std::optional{ static_cast<Unsigned>(*value) }
                                   : utils::TryParse<Unsigned>(text);
            if(raw && item.m_Value.SetInteger(*raw))
                writes.push_back(ModbusHoldingWrite{ index, *raw });
        }
    });
}
}

void Clear(ModbusDeviceLayout& layout)
{
    for(auto* items : { &layout.coils, &layout.inputStatus, &layout.holding, &layout.input })
        for(auto& item : *items)
            item->m_Value.Reset();
}

std::string Format(const ModbusDeviceLayout& layout)
{
    std::string out;
    AppendBoolTable(out, kCoilsHeading, layout.coils);
    AppendBoolTable(out, kInputStatusHeading, layout.inputStatus);
    AppendValueTable(out, kHoldingHeading, layout.holding);
    AppendValueTable(out, kInputHeading, layout.input);
    return out;
}

std::vector<ModbusWrite> Apply(ModbusDeviceLayout& layout, std::string_view text)
{
    std::vector<ModbusWrite> writes;
    std::ispanstream stream{ text };
    std::string line;
    Section section = Section::None;

    while(std::getline(stream, line))
    {
        /* Exported files are written with '\n', but one that has been through a
           Windows editor arrives with '\r\n' and the heading match then fails
           silently, importing nothing. */
        if(!line.empty() && line.back() == '\r')
            line.pop_back();

        if(line == kCoilsHeading)        { section = Section::Coils;            continue; }
        if(line == kInputStatusHeading)  { section = Section::InputStatus;      continue; }
        if(line == kHoldingHeading)      { section = Section::HoldingRegisters; continue; }
        if(line == kInputHeading)        { section = Section::InputRegisters;   continue; }

        const bool coils = section == Section::Coils;
        if(!coils && section != Section::HoldingRegisters)
            continue;

        const auto separator = line.rfind(':');
        if(separator == std::string::npos)
            continue;
        const std::string_view row{ line };
        const auto name = utils::detail::TrimView(row.substr(0, separator));
        const auto value = utils::detail::TrimView(row.substr(separator + 1));
        auto& items = coils ? layout.coils : layout.holding;
        for(std::size_t index = 0; index < items.size(); ++index)
        {
            auto& item = items[index];
            if(!item || item->m_Name != name)
                continue;
            if(coils)
            {
                if(const auto bit = ParseBool(value); bit && item->m_Value.SetInteger(*bit))
                    writes.push_back(ModbusCoilWrite{ index, *bit });
            }
            else
                ApplyHoldingValue(*item, index, value, writes);
            break;
        }
    }

    return writes;
}
}
