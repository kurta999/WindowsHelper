#pragma once

#include "utils/CSingleton.hpp"
#include "SettingsSchema.hpp"
#include "interface/IBasicGuiCustomization.hpp"
#include "interface/ISettingsBinding.hpp"

#include <functional>
#include <iosfwd>
#include <string_view>
#include <vector>

// !\brief Smallest main-frame size, and the default when none is remembered.
// These are settings defaults, so they live with the settings rather than in a
// GUI header - that include is what kept Settings bound to the GUI target.
constexpr int WINDOW_SIZE_X = 1024;
constexpr int WINDOW_SIZE_Y = 768;

// !\brief Which panels the main frame shows.
//
// The bit order has to match settings_schema::PageBit; UsedPagesBitsMatchTheSchema
// in the application tests pins that. The nameless struct is a Microsoft
// extension, which is why the schema next door works on a plain mask instead.
class UsedPages
{
public:
    union
    {
        uint16_t pages;
        struct
        {
            uint8_t main : 1;
            uint8_t escaper : 1;
            uint8_t debug : 1;
            uint8_t file_browser : 1;
            uint8_t cmd_executor : 1;
            uint8_t can : 1;
            uint8_t did : 1;
            uint8_t modbus_master : 1;
            uint8_t alarm_panel : 1;
            uint8_t time_tracker : 1;
            uint8_t log : 1;
        };
    };
};

class Settings : public CSingleton < Settings >, public ISettingsBinding
{
    friend class CSingleton < Settings >;

public:
    Settings() = default;
    ~Settings() = default;

    // !\brief Initialize settings
    void Init();

    // !\brief Load application settings from settings.ini file
    void LoadFile();

    // !\brief Save application settings to settings.ini file
    // !\param write_default_macros [in] If settings.ini file doesn't exists - write a few macro lines there as an example 
    void SaveFile(bool write_default_macros);

    // !\brief Register one subsystem's settings block.
    //
    // Registration order is the order the blocks appear in settings.ini. The
    // composition root registers everything before Init() runs, so Settings
    // itself no longer needs to know which subsystems exist or what they store.
    void RegisterBinding(ISettingsBinding& binding);

    // !\brief Drop every registered binding.
    void ClearBindings();

    // !\brief Where the current window size comes from when saving.
    //
    // Settings used to read it straight off the wxWidgets top window, which is
    // the only reason this class needed a GUI at all. The composition root
    // supplies the accessor instead.
    using WindowSizeProvider = std::function<LogicalSize()>;
    void SetWindowSizeProvider(WindowSizeProvider provider);

    // ISettingsBinding - Settings owns the [App] block itself.
    [[nodiscard]] std::string_view SettingsSection() const override { return "App"; }
    void LoadSettings(SettingsReader& reader) override;
    void SaveSettings(std::ostream& out, bool write_defaults) const override;

    // !\brief Minimize application on exit
    bool minimize_on_exit = false;

    // !\brief Start application as minimized
    bool minimize_on_startup = false;

    // !\brief Used pages
    UsedPages used_pages = {};

    // !\brief Default start page for application
    uint8_t default_page = 0;

    // !\brief Remember application window size when resized
    bool remember_window_size = false;

    // !\brief Main frame size
    LogicalSize window_size{ WINDOW_SIZE_X, WINDOW_SIZE_Y };

    // !\brief Num lock always on status
    bool always_on_numlock = false;

    // !\bried Shared drive mapped letter
    char shared_drive_letter = 'Z';

    // !\brief Crypto prices (currently ETH & BTC) update interval from coinbase.com [seconds]
    // !\note 0 - disabled
    uint16_t crypto_price_update = 5;

    // The panel list is plain text handling with no dependency on the running
    // application, so it lives in settings_schema where it can be tested.
    static UsedPages ParseUsedPagesFromString(const std::string& in)
    {
        UsedPages pages;
        pages.pages = settings_schema::ParseUsedPages(in);
        return pages;
    }

    static std::string ParseUsedPagesToString(UsedPages& in)
    {
        return settings_schema::FormatUsedPages(in.pages);
    }

private:
    std::vector<ISettingsBinding*> m_Bindings;
    WindowSizeProvider m_WindowSizeProvider;
};

