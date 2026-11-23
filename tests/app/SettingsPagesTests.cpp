// The bridge between the application's UsedPages accessors and the schema.
//
// UsedPages used to be a union over a nameless bitfield struct, which declared
// the panel bit order a second time and relied on this file to notice the two
// drifting apart. It is now a plain mask whose accessors are each defined from
// settings_schema::PageBit, so there is only one order left. What is still
// worth pinning is that each accessor names the bit it actually reads: swapping
// two of those one-liners would compile and would silently open the wrong page.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace
{
// !\brief One panel, named on both sides of the bridge.
struct PagePin
{
    bool (UsedPages::*reads)() const;
    settings_schema::PageBit bit;
    const char* name;
};

constexpr PagePin PAGE_PINS[] = {
    { &UsedPages::main, settings_schema::Page_Main, "Main" },
    { &UsedPages::escaper, settings_schema::Page_StringEscaper, "StringEscaper" },
    { &UsedPages::debug, settings_schema::Page_Debug, "Debug" },
    { &UsedPages::file_browser, settings_schema::Page_FileBrowser, "FileBrowser" },
    { &UsedPages::cmd_executor, settings_schema::Page_CmdExecutor, "CmdExecutor" },
    { &UsedPages::can, settings_schema::Page_CanSender, "CanSender" },
    { &UsedPages::did, settings_schema::Page_Did, "Did" },
    { &UsedPages::modbus_master, settings_schema::Page_ModbusMaster, "ModbusMaster" },
    { &UsedPages::alarm_panel, settings_schema::Page_AlarmPanel, "AlarmPanel" },
    { &UsedPages::time_tracker, settings_schema::Page_TimeTracker, "TimeTracker" },
    { &UsedPages::log, settings_schema::Page_Log, "Log" },
    { &UsedPages::backup, settings_schema::Page_Backup, "Backup" },
    { &UsedPages::mqtt_client, settings_schema::Page_MqttClient, "MqttClient" },
    { &UsedPages::protocol_servers, settings_schema::Page_ProtocolServers, "ProtocolServers" },
};
}

TEST(SettingsPagesTest, EachAccessorReadsItsOwnSchemaBit)
{
    for(const auto& pin : PAGE_PINS)
    {
        const UsedPages only_this{ static_cast<std::uint16_t>(pin.bit) };
        EXPECT_TRUE((only_this.*pin.reads)()) << pin.name << " does not read its own bit";

        // With every other panel enabled and this one off, it must read false.
        const UsedPages all_but_this{ static_cast<std::uint16_t>(
            settings_schema::Page_All & ~static_cast<std::uint16_t>(pin.bit)) };
        EXPECT_FALSE((all_but_this.*pin.reads)()) << pin.name << " reads a bit belonging to another panel";
    }
}

TEST(SettingsPagesTest, EnableSetsExactlyOneBit)
{
    for(const auto& pin : PAGE_PINS)
    {
        UsedPages pages;
        pages.Enable(pin.bit);
        EXPECT_EQ(pages.pages, static_cast<std::uint16_t>(pin.bit))
            << pin.name << " enabled something other than itself";
    }
}

TEST(SettingsPagesTest, EveryPanelNameIsUnderstoodByTheParser)
{
    for(const auto& pin : PAGE_PINS)
    {
        const UsedPages pages = Settings::ParseUsedPagesFromString(pin.name);
        EXPECT_EQ(pages.pages, static_cast<std::uint16_t>(pin.bit))
            << pin.name << " did not select exactly its own panel";
    }
}

TEST(SettingsPagesTest, EveryPanelIsCoveredByThePin)
{
    std::uint16_t all = 0;
    for(const auto& pin : PAGE_PINS)
        all |= static_cast<std::uint16_t>(pin.bit);

    EXPECT_EQ(all, static_cast<std::uint16_t>(settings_schema::Page_All))
        << "a panel exists in one of the two lists but not the other";
}

TEST(SettingsPagesTest, TheApplicationWrappersRoundTripAPanelList)
{
    UsedPages original;
    original.Enable(settings_schema::Page_Main);
    original.Enable(settings_schema::Page_ModbusMaster);
    original.Enable(settings_schema::Page_Log);

    std::string text = Settings::ParseUsedPagesToString(original);
    EXPECT_EQ(text, "Main, ModbusMaster, Log");
    EXPECT_EQ(Settings::ParseUsedPagesFromString(text).pages, original.pages);
}

TEST(SettingsPagesTest, TheAllPanelsMaskTheDefaultSettingsFileWritesIsAccepted)
{
    // SaveFile(write_default_macros) sets every bit before rendering the list.
    UsedPages everything{ 0xFFFF };

    const std::string text = Settings::ParseUsedPagesToString(everything);
    EXPECT_EQ(Settings::ParseUsedPagesFromString(text).pages,
        static_cast<std::uint16_t>(settings_schema::Page_All))
        << "the bits above the last panel are not panels and must not survive";
}
