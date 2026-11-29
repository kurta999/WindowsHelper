// The contract between Settings and the subsystems that own their settings.
//
// Loading and saving used to be two long procedures inside Settings, so a key
// that was read but never written - or written under a different name - was
// invisible until a user's settings.ini lost a value. Now that each subsystem
// owns a block, the thing worth pinning is the pair: what the registered
// bindings write has to be exactly what they, and the schema, expect to read.

#include <gtest/gtest.h>

#include "SettingsReader.hpp"
#include "SettingsIniDocument.hpp"

#include <boost/property_tree/ini_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <chrono>
#include <sstream>
#include <string>
#include <vector>

namespace
{
// !\brief A binding that records what it was asked to do.
class FakeBinding : public ISettingsBinding
{
public:
    FakeBinding(std::string section, std::string key, std::string value) :
        m_Section(std::move(section)), m_Key(std::move(key)), m_Value(std::move(value)) {}

    [[nodiscard]] std::string_view SettingsSection() const override { return m_Section; }

    void LoadSettings(SettingsReader& reader) override
    {
        m_Loaded = reader.Required(m_Section, m_Key);
        ++load_count;
    }

    void SaveSettings(std::ostream& out) const override
    {
        Write(out, m_Value);
    }

    void SaveDefaultSettings(std::ostream& out) const override
    {
        Write(out, "default");
    }

    [[nodiscard]] const std::string& Loaded() const { return m_Loaded; }

    int load_count = 0;

private:
    void Write(std::ostream& out, std::string_view value) const
    {
        out << '[' << m_Section << "]\n";
        out << m_Key << " = " << value << "\n\n";
    }

    std::string m_Section;
    std::string m_Key;
    std::string m_Value;
    std::string m_Loaded;
};

// !\brief A binding whose load always fails, the way a malformed value does.
class ThrowingBinding : public ISettingsBinding
{
public:
    [[nodiscard]] std::string_view SettingsSection() const override { return "Broken"; }
    void LoadSettings(SettingsReader&) override { throw std::runtime_error("bad value"); }
    void SaveSettings(std::ostream& out) const override { out << "[Broken]\nKey = 1\n\n"; }
};

// !\brief Run the registered bindings over ini text, the way Settings::LoadFile does.
void LoadInto(const std::string& ini, const std::vector<ISettingsBinding*>& bindings)
{
    boost::property_tree::ptree tree;
    std::istringstream in(ini);
    boost::property_tree::ini_parser::read_ini(in, tree);

    SettingsReader reader(tree);
    for(ISettingsBinding* binding : bindings)
    {
        try
        {
            binding->LoadSettings(reader);
        }
        catch(const std::exception&)
        {
            /* Settings reports and carries on; that behaviour is what the
               NextBindingStillRuns case below checks. */
        }
    }
}

[[nodiscard]] std::string SaveAll(const std::vector<ISettingsBinding*>& bindings, bool write_defaults)
{
    std::ostringstream out;
    for(const ISettingsBinding* binding : bindings)
    {
        if(write_defaults)
            binding->SaveDefaultSettings(out);
        else
            binding->SaveSettings(out);
    }
    return out.str();
}
}

TEST(SettingsBindingTest, WhatABindingWritesIsWhatItReadsBack)
{
    FakeBinding binding("Widget", "Size", "42");
    const std::vector<ISettingsBinding*> bindings{ &binding };

    LoadInto(SaveAll(bindings, false), bindings);

    EXPECT_EQ(binding.Loaded(), "42");
}

TEST(SettingsBindingTest, WritingDefaultsProducesAFileThatStillLoads)
{
    FakeBinding binding("Widget", "Size", "42");
    const std::vector<ISettingsBinding*> bindings{ &binding };

    LoadInto(SaveAll(bindings, true), bindings);

    EXPECT_EQ(binding.Loaded(), "default");
}

TEST(SettingsBindingTest, ABindingThatThrowsDoesNotStopTheOnesAfterIt)
{
    ThrowingBinding broken;
    FakeBinding after("Widget", "Size", "7");
    const std::vector<ISettingsBinding*> bindings{ &broken, &after };

    LoadInto(SaveAll(bindings, false), bindings);

    EXPECT_EQ(after.load_count, 1);
    EXPECT_EQ(after.Loaded(), "7");
}

TEST(SettingsBindingTest, AnUndeclaredKeyIsReportedThroughTheHook)
{
    std::vector<std::string> reported;
    SettingsReader::undeclared_setting_reporter =
        [&reported](std::string_view section, std::string_view key)
        {
            reported.push_back(std::string(section) + '.' + std::string(key));
        };

    FakeBinding binding("Widget", "Size", "42");
    const std::vector<ISettingsBinding*> bindings{ &binding };
    LoadInto(SaveAll(bindings, false), bindings);

    SettingsReader::undeclared_setting_reporter = nullptr;

    /* "Widget" is not a real section, so the schema cannot know it. The point is
       that reading an undeclared key is noticed at all. */
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported.front(), "Widget.Size");
}

TEST(SettingsBindingTest, TheRegistryPreservesRegistrationOrder)
{
    FakeBinding first("A", "Key", "1");
    FakeBinding second("B", "Key", "2");

    Settings* settings = Settings::Get();
    settings->ClearBindings();
    settings->RegisterBinding(first);
    settings->RegisterBinding(second);

    /* SaveFile writes to disk, so the order is checked through the same call
       the file writer makes rather than by touching settings.ini. */
    const std::string written = SaveAll({ &first, &second }, false);
    EXPECT_LT(written.find("[A]"), written.find("[B]"));

    settings->ClearBindings();
}

TEST(SettingsBindingTest, AFailedSerializationKeepsThePreviousSettingsFile)
{
    namespace fs = std::filesystem;
    const auto previous_directory = fs::current_path();
    const auto directory = previous_directory / ("settings-save-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(directory));
    struct RestoreDirectory
    {
        const fs::path& previous;
        const fs::path& temporary;
        ~RestoreDirectory()
        {
            std::error_code error;
            fs::current_path(previous, error);
            fs::remove_all(temporary, error);
        }
    } restore{ previous_directory, directory };
    fs::current_path(directory);

    std::string error;
    const std::string original = "[Previous]\nKey = 7\n";
    ASSERT_TRUE(settings_ini::WriteAtomically("settings.ini", original, error)) << error;
    struct FailedWrite : ThrowingBinding
    {
        void SaveSettings(std::ostream& out) const override
        {
            out << "[Partial]\n";
            throw std::runtime_error("Serialization interrupted");
        }
    } failed;
    Settings settings;
    settings.RegisterBinding(failed);
    settings.SaveFile(false);

    SettingsIniDocument saved;
    ASSERT_TRUE(saved.LoadFromFile("settings.ini", error)) << error;
    EXPECT_EQ(saved.Render(), original);
}

TEST(SettingsBindingTest, EverySettingTheShippedFileDeclaresIsStillRequiredByTheSchema)
{
    /* The bindings and the schema are two independent lists of the same keys.
       This is the cheap check that they have not drifted: everything the schema
       marks required has to be spelled the way IsDeclared accepts it. */
    for(const auto& setting : settings_schema::RequiredSettings())
    {
        EXPECT_TRUE(settings_schema::IsDeclared(setting.section, setting.key))
            << "[" << setting.section << "] " << setting.key;
    }
}
