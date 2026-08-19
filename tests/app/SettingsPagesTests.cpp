// The bridge between the application's UsedPages bitfield and the schema.
//
// settings_schema works on a plain bit mask because a nameless struct inside a
// union is a Microsoft extension, and the schema has to compile in the
// dependency-free build that CI runs under sanitizers. That leaves one thing
// nobody would notice going wrong: the two bit orders drifting apart. Adding a
// panel in the middle of the UsedPages declaration and appending it to the
// schema enum would silently move every panel after it.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace
{
// !\brief One panel, named on both sides of the bridge.
//
// A bit-field member has no address, so the application side is a setter
// rather than a pointer to member.
struct PagePin
{
    void (*set)(UsedPages&);
    std::uint16_t bit;
    const char* name;
};

constexpr PagePin PAGE_PINS[] = {
    { [](UsedPages& p) { p.main = 1; }, settings_schema::Page_Main, "Main" },
    { [](UsedPages& p) { p.escaper = 1; }, settings_schema::Page_StringEscaper, "StringEscaper" },
    { [](UsedPages& p) { p.debug = 1; }, settings_schema::Page_Debug, "Debug" },
    { [](UsedPages& p) { p.file_browser = 1; }, settings_schema::Page_FileBrowser, "FileBrowser" },
    { [](UsedPages& p) { p.cmd_executor = 1; }, settings_schema::Page_CmdExecutor, "CmdExecutor" },
    { [](UsedPages& p) { p.can = 1; }, settings_schema::Page_CanSender, "CanSender" },
    { [](UsedPages& p) { p.did = 1; }, settings_schema::Page_Did, "Did" },
    { [](UsedPages& p) { p.modbus_master = 1; }, settings_schema::Page_ModbusMaster, "ModbusMaster" },
    { [](UsedPages& p) { p.alarm_panel = 1; }, settings_schema::Page_AlarmPanel, "AlarmPanel" },
    { [](UsedPages& p) { p.time_tracker = 1; }, settings_schema::Page_TimeTracker, "TimeTracker" },
    { [](UsedPages& p) { p.log = 1; }, settings_schema::Page_Log, "Log" },
};
}

TEST(SettingsPagesTest, UsedPagesBitsMatchTheSchema)
{
    for(const auto& pin : PAGE_PINS)
    {
        UsedPages pages;
        pages.pages = 0;
        pin.set(pages);

        EXPECT_EQ(pages.pages, pin.bit) << pin.name << " sits on a different bit in the two places";
    }
}

TEST(SettingsPagesTest, EveryPanelNameIsUnderstoodByTheParser)
{
    for(const auto& pin : PAGE_PINS)
    {
        const UsedPages pages = Settings::ParseUsedPagesFromString(pin.name);
        EXPECT_EQ(pages.pages, pin.bit) << pin.name << " did not select exactly its own panel";
    }
}

TEST(SettingsPagesTest, EveryPanelIsCoveredByThePin)
{
    UsedPages all;
    all.pages = 0;
    for(const auto& pin : PAGE_PINS)
        all.pages |= pin.bit;

    EXPECT_EQ(all.pages, static_cast<std::uint16_t>(settings_schema::Page_All))
        << "a panel exists in one of the two lists but not the other";
}

TEST(SettingsPagesTest, TheApplicationWrappersRoundTripAPanelList)
{
    UsedPages original;
    original.pages = 0;
    original.main = 1;
    original.modbus_master = 1;
    original.log = 1;

    std::string text = Settings::ParseUsedPagesToString(original);
    EXPECT_EQ(text, "Main, ModbusMaster, Log");
    EXPECT_EQ(Settings::ParseUsedPagesFromString(text).pages, original.pages);
}

TEST(SettingsPagesTest, TheAllPanelsMaskTheDefaultSettingsFileWritesIsAccepted)
{
    // SaveFile(write_default_macros) sets every bit before rendering the list.
    UsedPages everything;
    everything.pages = 0xFFFF;

    const std::string text = Settings::ParseUsedPagesToString(everything);
    EXPECT_EQ(Settings::ParseUsedPagesFromString(text).pages,
        static_cast<std::uint16_t>(settings_schema::Page_All))
        << "the bits above the last panel are not panels and must not survive";
}
