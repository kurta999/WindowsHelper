#include "TestFramework.hpp"

#include "SettingsWriter.hpp"

#include <sstream>
#include <string>

namespace
{
std::string Written(void (*write)(SettingsWriter&))
{
    std::ostringstream out;
    SettingsWriter writer(out);
    write(writer);
    return out.str();
}
}

TEST_CASE(SettingsWriterOpensWithItsSectionHeader)
{
    std::ostringstream out;
    SettingsWriter writer(out, "AntiLock");
    EXPECT_EQ(out.str(), std::string("[AntiLock]\n"));
}

TEST_CASE(SettingsWriterWritesAKeyAndValue)
{
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Key("Timeout", 30); }),
        std::string("Timeout = 30\n"));
}

TEST_CASE(SettingsWriterPutsANoteBehindAHash)
{
    /* The exact spacing sixteen implementations wrote by hand: one space, the
       hash, one space, then the note. */
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Key("Timeout", 30, "Seconds"); }),
        std::string("Timeout = 30 # Seconds\n"));
}

TEST_CASE(SettingsWriterOmitsTheHashWhenThereIsNoNote)
{
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Key("Enable", true, ""); }),
        std::string("Enable = 1\n"));
}

TEST_CASE(SettingsWriterWritesABoolAsAOneOrAZero)
{
    /* What the ini loader reads back. std::boolalpha on the stream would break
       every Enable key in the file. */
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Key("Enable", true).Key("Enable", false); }),
        std::string("Enable = 1\nEnable = 0\n"));
}

TEST_CASE(SettingsWriterWritesAStandaloneComment)
{
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Comment("Toggle TCP server"); }),
        std::string("# Toggle TCP server\n"));
}

TEST_CASE(SettingsWriterWritesABlankLine)
{
    EXPECT_EQ(Written([](SettingsWriter& w) { w.Blank(); }), std::string("\n"));
}

TEST_CASE(SettingsWriterChainsAWholeBlock)
{
    std::ostringstream out;
    SettingsWriter(out, "CorsairHid")
        .Key("Enable", 1)
        .Key("DebouncingInterval", 40)
        .Blank();

    EXPECT_EQ(out.str(), std::string("[CorsairHid]\nEnable = 1\nDebouncingInterval = 40\n\n"));
}

TEST_CASE(SettingsWriterStartsFurtherSectionsOnTheSameStream)
{
    /* The macro keys and the numbered backups both write a family of sections
       through one writer. */
    std::ostringstream out;
    SettingsWriter writer(out, "BackupSettings");
    writer.Key("BackupFileFormat", "%Y")
        .Blank()
        .Section("Backup_1")
        .Key("MaxBackups", 5);

    EXPECT_EQ(out.str(),
        std::string("[BackupSettings]\nBackupFileFormat = %Y\n\n[Backup_1]\nMaxBackups = 5\n"));
}

TEST_CASE(SettingsWriterCanWriteAboveItsFirstSection)
{
    std::ostringstream out;
    SettingsWriter writer(out);
    writer.Comment("Possible macro keywords: ").Blank().Section("Macro_Config");

    EXPECT_EQ(out.str(), std::string("# Possible macro keywords: \n\n[Macro_Config]\n"));
}
