// Tests for the XML loaders the application actually uses.
//
// There used to be a second, parallel XML layer (xml_config) with its own
// tests. It had no callers, and its formats disagreed with the real ones in
// ways that would have corrupted a user's configuration had it ever been wired
// up - DIDs under <ID> where the loader reads <DID>, alarm keys under
// <TriggerKey> where the loader reads <Key>, "Macro" where the loader expects
// "macro" - besides silently dropping every colour, font and bold flag. It is
// gone; the properties it checked are checked here, on the code that reads the
// files the user edits.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
class ScopedTempDirectory
{
public:
    ScopedTempDirectory() :
        m_path(std::filesystem::temp_directory_path() /
            ("windowshelper-xml-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    [[nodiscard]] std::filesystem::path File(const std::string& name) const { return m_path / name; }

private:
    std::filesystem::path m_path;
};

void WriteFile(const std::filesystem::path& path, std::string_view content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
}

[[nodiscard]] std::filesystem::path RepositoryFile(const char* name)
{
    return std::filesystem::path(WINDOWSHELPER_SOURCE_DIR) / name;
}

[[nodiscard]] std::string HexOf(const std::vector<std::uint8_t>& data)
{
    std::string text;
    utils::ConvertHexBufferToString(data, text);
    return text;
}
}

/* --- The transmit list --- */

TEST(CanTxXmlTest, AFrameSurvivesASaveAndLoadRoundTripIncludingItsStyling)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("TxList.xml");

    std::vector<std::uint8_t> payload{ 0x00, 0xAB, 0xFF };
    std::vector<std::unique_ptr<CanTxEntry>> saved;
    saved.push_back(std::make_unique<CanTxEntry>(0x123u, payload.data(),
        static_cast<std::uint8_t>(payload.size()), 100u, std::uint8_t{ 2 }, std::uint8_t{ 1 },
        "O'Brien & <diagnostic>", std::optional<std::uint32_t>{ 0xFF0000 },
        std::optional<std::uint32_t>{ 0x123456 }, std::optional<bool>{ true },
        std::optional<float>{ 2.5f }, std::optional<std::string>{ "Consolas" }));

    XmlCanEntryLoader loader;
    ASSERT_TRUE(loader.Save(path, saved));

    std::vector<std::unique_ptr<CanTxEntry>> reloaded;
    ASSERT_TRUE(loader.Load(path, reloaded));

    ASSERT_EQ(reloaded.size(), 1u);
    EXPECT_EQ(reloaded[0]->id, 0x123u);
    EXPECT_EQ(reloaded[0]->data, payload);
    EXPECT_EQ(reloaded[0]->period, 100u);
    EXPECT_EQ(reloaded[0]->log_level, 2u);
    EXPECT_EQ(reloaded[0]->favourite_level, 1u);
    EXPECT_EQ(reloaded[0]->comment, "O'Brien & <diagnostic>")
        << "XML special characters have to survive the escaping";

    // The styling is exactly what the parallel loader used to throw away.
    ASSERT_TRUE(reloaded[0]->m_color.has_value());
    EXPECT_EQ(*reloaded[0]->m_color, 0xFF0000u);
    ASSERT_TRUE(reloaded[0]->m_bg_color.has_value());
    EXPECT_EQ(*reloaded[0]->m_bg_color, 0x123456u);
    EXPECT_TRUE(reloaded[0]->m_is_bold);
    EXPECT_FLOAT_EQ(reloaded[0]->m_scale, 2.5f);
    EXPECT_EQ(reloaded[0]->m_font_face, "Consolas");
}

TEST(CanTxXmlTest, AFrameWithoutStylingLoadsWithoutIt)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("TxList.xml");
    WriteFile(path, R"(<CanUsbXml>
    <Frame>
        <ID>2C7</ID>
        <Data>AA BB CC</Data>
        <Period>0</Period>
        <LogLevel>0</LogLevel>
        <Favourite>1</Favourite>
        <Comment>plain</Comment>
    </Frame>
</CanUsbXml>)");

    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_FALSE(entries[0]->m_color.has_value());
    EXPECT_FALSE(entries[0]->m_bg_color.has_value());
    EXPECT_FALSE(entries[0]->m_is_bold);
    EXPECT_FLOAT_EQ(entries[0]->m_scale, 1.0f);
    EXPECT_EQ(HexOf(entries[0]->data), "AA BB CC") << "the Data field is read with its spaces";
}

TEST(CanTxXmlTest, AFrameWithAnUnusableIdOrPayloadIsSkippedAndTheRestIsKept)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("TxList.xml");
    WriteFile(path, R"(<CanUsbXml>
    <Frame>
        <ID>NOTHEX</ID>
        <Data>AA</Data><Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>bad id</Comment>
    </Frame>
    <Frame>
        <ID>200</ID>
        <Data>ZZ</Data><Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>bad data</Comment>
    </Frame>
    <Frame>
        <ID>300</ID>
        <Data>0102</Data><Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>good</Comment>
    </Frame>
</CanUsbXml>)");

    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 1u) << "only the well-formed frame should have survived";
    EXPECT_EQ(entries[0]->id, 0x300u);
    EXPECT_EQ(entries[0]->comment, "good");
}

TEST(CanTxXmlTest, ASecondFrameWithTheSameIdIsSkipped)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("TxList.xml");
    WriteFile(path, R"(<CanUsbXml>
    <Frame><ID>100</ID><Data>01</Data><Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>first</Comment></Frame>
    <Frame><ID>100</ID><Data>02</Data><Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>second</Comment></Frame>
</CanUsbXml>)");

    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0]->comment, "first") << "the first definition wins";
}

TEST(CanTxXmlTest, APayloadLongerThanACanFrameIsTruncatedToEightBytes)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("TxList.xml");
    WriteFile(path, R"(<CanUsbXml>
    <Frame><ID>100</ID><Data>00112233445566778899AABB</Data>
    <Period>0</Period><LogLevel>0</LogLevel><Favourite>0</Favourite><Comment>x</Comment></Frame>
</CanUsbXml>)");

    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;
    ASSERT_TRUE(loader.Load(path, entries));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0]->data.size(), 8u);
    EXPECT_EQ(HexOf(entries[0]->data), "00 11 22 33 44 55 66 77");
}

TEST(CanTxXmlTest, AMissingOrMalformedFileIsReportedRatherThanThrowing)
{
    ScopedTempDirectory temp;
    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;

    EXPECT_FALSE(loader.Load(temp.File("does-not-exist.xml"), entries));

    const auto truncated = temp.File("truncated.xml");
    WriteFile(truncated, "<CanUsbXml><Frame><ID>100");
    EXPECT_FALSE(loader.Load(truncated, entries));

    const auto wrong_root = temp.File("wrong_root.xml");
    WriteFile(wrong_root, "<SomethingElse></SomethingElse>");
    EXPECT_FALSE(loader.Load(wrong_root, entries));

    const auto incomplete = temp.File("incomplete.xml");
    WriteFile(incomplete, "<CanUsbXml><Frame><ID>100</ID></Frame></CanUsbXml>");
    EXPECT_FALSE(loader.Load(incomplete, entries)) << "a frame without Data must be reported";
}

TEST(CanTxXmlTest, TheTransmitListThisProjectShipsIsUnderstood)
{
    XmlCanEntryLoader loader;
    std::vector<std::unique_ptr<CanTxEntry>> entries;
    ASSERT_TRUE(loader.Load(RepositoryFile("TxList.xml"), entries));
    ASSERT_FALSE(entries.empty()) << "the shipped example defines no usable frame";

    for(const auto& entry : entries)
    {
        EXPECT_LE(entry->id, 0x1FFFFFFFu);
        EXPECT_LE(entry->data.size(), 8u);
    }
}

/* --- The receive list --- */

TEST(CanRxXmlTest, CommentsAndLogLevelsSurviveASaveAndLoadRoundTrip)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("RxList.xml");

    std::unordered_map<std::uint32_t, std::string> comments{
        { 0x18DAF110u, "Antwort & Ruckmeldung <ok>" },
        { 0x4EEu, "plain" },
    };
    std::unordered_map<std::uint32_t, std::uint8_t> levels{ { 0x18DAF110u, 3 }, { 0x4EEu, 0 } };

    XmlCanRxEntryLoader loader;
    ASSERT_TRUE(loader.Save(path, comments, levels));

    std::unordered_map<std::uint32_t, std::string> reloaded_comments;
    std::unordered_map<std::uint32_t, std::uint8_t> reloaded_levels;
    ASSERT_TRUE(loader.Load(path, reloaded_comments, reloaded_levels));

    EXPECT_EQ(reloaded_comments, comments);
    EXPECT_EQ(reloaded_levels, levels);
}

TEST(CanRxXmlTest, AFrameWithAnUnusableIdIsSkipped)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("RxList.xml");
    WriteFile(path, R"(<CanUsbRxXml>
    <Frame><ID>XYZ</ID><Comment>bad</Comment><LogLevel>1</LogLevel></Frame>
    <Frame><ID>4EE</ID><Comment>good</Comment><LogLevel>1</LogLevel></Frame>
</CanUsbRxXml>)");

    XmlCanRxEntryLoader loader;
    std::unordered_map<std::uint32_t, std::string> comments;
    std::unordered_map<std::uint32_t, std::uint8_t> levels;
    ASSERT_TRUE(loader.Load(path, comments, levels));

    ASSERT_EQ(comments.size(), 1u);
    EXPECT_EQ(comments.at(0x4EEu), "good");
}

TEST(CanRxXmlTest, TheReceiveListThisProjectShipsIsUnderstood)
{
    XmlCanRxEntryLoader loader;
    std::unordered_map<std::uint32_t, std::string> comments;
    std::unordered_map<std::uint32_t, std::uint8_t> levels;
    ASSERT_TRUE(loader.Load(RepositoryFile("RxList.xml"), comments, levels));
    EXPECT_FALSE(comments.empty());
    EXPECT_EQ(comments.size(), levels.size());
}

/* --- The frame mapping --- */

TEST(CanMappingXmlTest, FieldsAndTheirStylingSurviveASaveAndLoadRoundTrip)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("FrameMapping.xml");

    CanMapping mapping;
    mapping[0x321u].try_emplace(0, std::make_unique<CanMap>("Ready", CBT_BOOL, 1, 0, 1,
        "Ready & enabled", 0xFF0000u, 0x00FF00u, true, 2.5f));
    mapping[0x321u].try_emplace(8, std::make_unique<CanMap>("Speed", CBT_UI16, 16, 0, 65535,
        "km/h <scaled>\nsecond line", 0u, 0xFFFFFFu, false, 1.0f));

    CanFrameMetadataMap metadata;
    metadata[0x321u] = CanFrameMetadata{ "Powertrain <status>", 8, 'R' };

    XmlCanMappingLoader loader;
    ASSERT_TRUE(loader.Save(path, mapping, metadata));

    CanMapping reloaded;
    CanFrameMetadataMap reloaded_metadata;
    ASSERT_TRUE(loader.Load(path, reloaded, reloaded_metadata));

    ASSERT_TRUE(reloaded_metadata.contains(0x321u));
    EXPECT_EQ(reloaded_metadata.at(0x321u).name, "Powertrain <status>");
    EXPECT_EQ(reloaded_metadata.at(0x321u).size, 8u);
    EXPECT_EQ(reloaded_metadata.at(0x321u).direction, 'R');

    ASSERT_TRUE(reloaded.contains(0x321u));
    ASSERT_EQ(reloaded.at(0x321u).size(), 2u);

    const auto& ready = reloaded.at(0x321u).at(0);
    EXPECT_EQ(ready->m_Name, "Ready");
    EXPECT_EQ(ready->m_Type, CBT_BOOL);
    EXPECT_EQ(ready->m_Size, 1u);
    EXPECT_EQ(ready->m_Description, "Ready & enabled");
    EXPECT_EQ(ready->m_color, 0xFF0000u);
    EXPECT_TRUE(ready->m_is_bold);
    EXPECT_FLOAT_EQ(ready->m_scale, 2.5f);

    const auto& speed = reloaded.at(0x321u).at(8);
    EXPECT_EQ(speed->m_Name, "Speed");
    EXPECT_EQ(speed->m_Type, CBT_UI16);
    EXPECT_EQ(speed->m_Description, "km/h <scaled>\nsecond line")
        << "an embedded newline is written escaped and has to come back as a newline";
}

TEST(CanMappingXmlTest, AFieldWithAnUnknownTypeOrADuplicateOffsetIsSkipped)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("FrameMapping.xml");
    WriteFile(path, R"(<CanFrameMapping>
    <Frame>
        <ID>123</ID><Name>x</Name><Size>8</Size><Direction>T</Direction>
        <Mapping offset="0" len="8" type="mystery">unknown type</Mapping>
        <Mapping offset="8" len="8" type="uint8_t">first</Mapping>
        <Mapping offset="8" len="1" type="bool">duplicate offset</Mapping>
    </Frame>
</CanFrameMapping>)");

    XmlCanMappingLoader loader;
    CanMapping mapping;
    CanFrameMetadataMap metadata;
    ASSERT_TRUE(loader.Load(path, mapping, metadata));

    ASSERT_TRUE(mapping.contains(0x123u));
    ASSERT_EQ(mapping.at(0x123u).size(), 1u);
    EXPECT_EQ(mapping.at(0x123u).at(8)->m_Name, "first") << "the first field at an offset wins";
}

TEST(CanMappingXmlTest, DeclaredRangesAreClampedToWhatTheTypeCanHold)
{
    ScopedTempDirectory temp;
    const auto path = temp.File("FrameMapping.xml");
    WriteFile(path, R"(<CanFrameMapping>
    <Frame>
        <ID>123</ID><Name>x</Name><Size>8</Size><Direction>T</Direction>
        <Mapping offset="0" len="8" type="uint8_t" min="-100" max="9000">clamped</Mapping>
    </Frame>
</CanFrameMapping>)");

    XmlCanMappingLoader loader;
    CanMapping mapping;
    CanFrameMetadataMap metadata;
    ASSERT_TRUE(loader.Load(path, mapping, metadata));

    ASSERT_TRUE(mapping.contains(0x123u));
    const auto& field = mapping.at(0x123u).at(0);
    EXPECT_GE(field->m_MinVal, 0) << "a uint8_t cannot go below zero";
    EXPECT_LE(field->m_MaxVal, 255) << "a uint8_t cannot go above 255";
}

TEST(CanMappingXmlTest, TheFrameMappingThisProjectShipsIsUnderstood)
{
    XmlCanMappingLoader loader;
    CanMapping mapping;
    CanFrameMetadataMap metadata;
    ASSERT_TRUE(loader.Load(RepositoryFile("FrameMapping.xml"), mapping, metadata));

    ASSERT_FALSE(metadata.empty()) << "the shipped example defines no frame";
    for(const auto& [frame_id, fields] : mapping)
    {
        EXPECT_TRUE(metadata.contains(frame_id)) << "a mapped frame with no metadata";
        for(const auto& [offset, field] : fields)
        {
            EXPECT_NE(field->m_Type, CBT_INVALID);
            EXPECT_FALSE(field->m_Name.empty());
        }
    }
}
