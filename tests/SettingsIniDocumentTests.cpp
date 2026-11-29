#include "TestFramework.hpp"

#include "SettingsIniDocument.hpp"

#include <barrier>
#include <chrono>
#include <future>
#include <iostream>

TEST_CASE(SettingsIniDocumentChangesOnlyTheSelectedMacroBinding)
{
    const std::string original =
        "[App]\r\nKey = 1 # preserve\r\n\r\n[Keys_Global]\r\nG1 = DELAY[1]\r\n\r\n"
        "[Keys_Macro1]\r\nAppName = Notepad\r\n# actions\r\nG2 = KEY_TYPE[other # text]\r\n";
    SettingsIniDocument doc;
    std::string error;
    ASSERT_TRUE(doc.Parse(original, error));
    EXPECT_TRUE(doc.SetMacroBinding("Keys_Macro1", "G1", "KEY_TYPE[new # text]", error));
    EXPECT_EQ(doc.Render(), original + "G1 = KEY_TYPE[new # text]\r\n");
    EXPECT_TRUE(doc.SetMacroBinding("Keys_Macro1", "G1", std::nullopt, error));
    EXPECT_EQ(doc.Render(), original);
}

TEST_CASE(SettingsIniDocumentCanAddTheFirstBindingToAnEmptyGlobalProfile)
{
    SettingsIniDocument doc;
    std::string error;
    ASSERT_TRUE(doc.Parse("[App]\nKey = 1\n[Keys_Global]", error));
    EXPECT_TRUE(doc.SetMacroBinding("Keys_Global", "G18", "DELAY[30]", error));
    EXPECT_EQ(doc.Render(), std::string("[App]\nKey = 1\n[Keys_Global]\nG18 = DELAY[30]\n"));
}

#include <filesystem>
#include <string>

TEST_CASE(SettingsIniDocumentExcludesComplexEditors)
{
    const std::string input =
        "[Macro_Config]\r\nUseAdvancedKeyBinding = 1\r\n"
        "[Keys_Global]\r\nF1 = KEY_TYPE[test]\r\n"
        "[CmdExecutor]\r\nCommand = dir\r\n"
        "[BackupSettings]\r\nBackupFileFormat = format\r\n"
        "[Backup_1]\r\nFrom = source\r\n"
        "[App]\r\nMinimizeOnExit = 0\r\n";

    SettingsIniDocument document;
    std::string error;
    ASSERT_TRUE(document.Parse(input, error));
    ASSERT_EQ(document.Entries().size(), std::size_t{1});
    EXPECT_EQ(document.Entries()[0].section, std::string("App"));
    EXPECT_EQ(document.Entries()[0].key, std::string("MinimizeOnExit"));
}

TEST_CASE(SettingsIniDocumentPreservesFormattingCommentsAndExcludedSections)
{
    const std::string input =
        "# heading\n"
        "[Keys_Global]\nF1 = KEY_TYPE[unchanged]\n\n"
        "[Sensors]\nEnable = 1 # Toggle TCP server\nMeasurementForward = \n\n"
        "[Backup_1]\nFrom = C:\\source\n";

    SettingsIniDocument document;
    std::string error;
    ASSERT_TRUE(document.Parse(input, error));
    ASSERT_EQ(document.Entries().size(), std::size_t{2});

    document.Entries()[0].value = "0";
    document.Entries()[1].value = "192.168.0.2";

    EXPECT_EQ(document.Render(),
        std::string(
            "# heading\n"
            "[Keys_Global]\nF1 = KEY_TYPE[unchanged]\n\n"
            "[Sensors]\nEnable = 0 # Toggle TCP server\nMeasurementForward = 192.168.0.2\n\n"
            "[Backup_1]\nFrom = C:\\source\n"));
}

TEST_CASE(SettingsIniDocumentAcceptsEmptyValuesAndInlineSemicolonComments)
{
    const std::string input =
        "[COM_Backend]\r\nRemoteTcpIp =   ; optional destination\r\n";

    SettingsIniDocument document;
    std::string error;
    ASSERT_TRUE(document.Parse(input, error));
    ASSERT_EQ(document.Entries().size(), std::size_t{1});
    EXPECT_TRUE(document.Entries()[0].value.empty());
    EXPECT_EQ(document.Entries()[0].comment, std::string("optional destination"));

    document.Entries()[0].value = "host.example";
    EXPECT_EQ(document.Render(),
        std::string("[COM_Backend]\r\nRemoteTcpIp =   host.example; optional destination\r\n"));
}
TEST_CASE(SettingsIniDocumentSurvivesAFileRoundTrip)
{
    /* The temp-write-then-atomic-replace lived inside the settings dialog,
       where a wxDialog owned the file-durability rule and nothing could test
       it. It is the document's job now. */
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "windowshelper-inidoc-test.ini";
    const std::filesystem::path temp = path.string() + ".tmp";
    std::filesystem::remove(path);

    SettingsIniDocument original;
    std::string error;
    EXPECT_TRUE(original.Parse("[Section]\n# a comment\nKey = 1\n", error));
    EXPECT_TRUE(original.SaveToFileAtomically(path, error));

    SettingsIniDocument reloaded;
    EXPECT_TRUE(reloaded.LoadFromFile(path, error));
    EXPECT_TRUE(reloaded.Render() == original.Render());

    /* The temporary must not survive a successful replace. */
    EXPECT_TRUE(!std::filesystem::exists(temp));
    std::filesystem::remove(path);
}

TEST_CASE(SettingsIniDocumentReportsAnUnreadableFile)
{
    SettingsIniDocument document;
    std::string error;
    EXPECT_TRUE(!document.LoadFromFile("does-not-exist-anywhere.ini", error));
    EXPECT_TRUE(!error.empty());
}

TEST_CASE(SettingsWritersLeaveOneCompleteFileAndCleanUpTheirOwnTemporaries)
{
    namespace fs = std::filesystem;
    const auto directory = fs::current_path() / ("settings-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(directory));
    struct Cleanup
    {
        const fs::path& directory;
        ~Cleanup() { std::error_code error; fs::remove_all(directory, error); }
    } cleanup{ directory };

    const auto path = directory / "settings.ini";
    const std::string first = "[Test]\nValue = " + std::string(256 * 1024, 'a') + "\n";
    const std::string second = "[Test]\nValue = " + std::string(256 * 1024, 'b') + "\n";
    std::barrier start(2);
    auto save = [&](const std::string& value)
    {
        std::string error;
        start.arrive_and_wait();
        const bool saved = settings_ini::WriteAtomically(path, value, error);
        if(!saved)
            std::cerr << error << '\n';
        return saved;
    };
    auto writer = std::async(std::launch::async, [&] { return save(first); });
    EXPECT_TRUE(save(second));
    EXPECT_TRUE(writer.get());

    std::string error;
    SettingsIniDocument saved;
    ASSERT_TRUE(saved.LoadFromFile(path, error));
    const auto contents = saved.Render();
    EXPECT_TRUE(contents == first || contents == second);
    EXPECT_EQ(std::distance(fs::directory_iterator(directory), fs::directory_iterator()), 1);

    const auto blocked = directory / "destination";
    ASSERT_TRUE(fs::create_directory(blocked));
    EXPECT_TRUE(!settings_ini::WriteAtomically(blocked, first, error));
    EXPECT_TRUE(fs::is_directory(blocked));
    EXPECT_EQ(std::distance(fs::directory_iterator(directory), fs::directory_iterator()), 2);
}

